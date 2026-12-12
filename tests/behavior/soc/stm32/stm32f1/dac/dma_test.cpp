/**
 * \file            dma_test.cpp
 * \brief           Verify F103ZE finite DAC DMA and independent digital latch
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/dac/dma.h"
#include "system/platform.h"
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
constexpr uintptr_t mmio = PERIPH_BASE;
constexpr uintptr_t sram = SRAM_BASE;
constexpr size_t mmio_size = 0x24000U;
constexpr size_t sram_size = 0x10000U;
constexpr uint16_t idle_code = 123U;
constexpr uint16_t first_code = 0x143U;
constexpr uint16_t final_code = 0xBEDU;
constexpr uint32_t rate = 10000U;
constexpr uint32_t lane_events = DMA_ISR_TCIF3 | DMA_ISR_HTIF3 | DMA_ISR_TEIF3;

struct Vector {
    uint32_t enabled;
    uint32_t pending;
    uint32_t active;
    uint32_t priority;
};

Vector dma_vector;
Vector timer_vector;
nx_time_us_t now;
nx_time_us_t update_at;
nx_time_us_t latch_at;
uint32_t pending_code;
unsigned trigger_count;
unsigned dma_count;
bool refuse_dma_disable;
bool dma_request_pending;
bool hold_dma_ack;
bool refuse_dac_reset_release;

Vector& vector(IRQn_Type irq) {
    EXPECT_TRUE(irq == DMA2_Channel3_IRQn || irq == TIM6_IRQn);
    return irq == DMA2_Channel3_IRQn ? dma_vector : timer_vector;
}

volatile uint32_t& dma_status() {
    return *const_cast<volatile uint32_t*>(&DMA2->ISR);
}

void set_output(uint32_t code) {
    *const_cast<volatile uint32_t*>(&DAC->DOR1) = code;
}

nx_time_us_t period() {
    return (static_cast<nx_time_us_t>(TIM6->PSC + 1U) * (TIM6->ARR + 1U) + 7U) /
           8U;
}

/** \brief An outstanding DAC request is released on DMA acknowledgement. */
void acknowledge_dma_request() {
    constexpr uint32_t control = DAC_CR_EN1 | DAC_CR_DMAEN1;
    if (!dma_request_pending || hold_dma_ack ||
        (RCC->APB1ENR & RCC_APB1ENR_DACEN) == 0U ||
        (RCC->AHBENR & RCC_AHBENR_DMA2EN) == 0U ||
        (DAC->CR & control) != control ||
        (DMA2_Channel3->CCR & DMA_CCR_EN) == 0U || DMA2_Channel3->CNDTR == 0U)
        return;

    dma_request_pending = false;
    const auto* frames = reinterpret_cast<const uint16_t*>(DMA2_Channel3->CMAR);
    DAC->DHR12R1 = frames[dma_count++];
    if (--DMA2_Channel3->CNDTR == 0U) {
        dma_status() |= DMA_ISR_GIF3 | DMA_ISR_TCIF3;
        if ((DMA2_Channel3->CCR & DMA_CCR_TCIE) != 0U)
            dma_vector.pending = 1U;
    }
}

/** \brief RM0008: trigger captures DHR, the next DMA write fills DHR. */
void trigger() {
    constexpr uint32_t mask = DAC_CR_EN1 | DAC_CR_TEN1 | DAC_CR_TSEL1;
    if ((DAC->CR & mask) != (DAC_CR_EN1 | DAC_CR_TEN1))
        return;
    pending_code = DAC->DHR12R1;
    latch_at = now + 1U;
    ++trigger_count;
    if ((DAC->CR & DAC_CR_DMAEN1) != 0U)
        dma_request_pending = true;
    acknowledge_dma_request();
}

void advance() {
    ++now;
    if (latch_at != 0U && now >= latch_at) {
        set_output(pending_code);
        latch_at = 0U;
    }
    if (update_at == 0U || now < update_at)
        return;
    TIM6->CNT = 0U;
    if ((TIM6->CR1 & TIM_CR1_OPM) != 0U)
        TIM6->CR1 &= ~static_cast<uint32_t>(TIM_CR1_CEN);
    update_at = (TIM6->CR1 & TIM_CR1_CEN) != 0U ? now + period() : 0U;
    if ((TIM6->CR1 & TIM_CR1_UDIS) == 0U) {
        TIM6->SR |= TIM_SR_UIF;
        if ((TIM6->CR2 & TIM_CR2_MMS) == TIM_CR2_MMS_1)
            trigger();
    }
}

void* map_at(uintptr_t address, size_t size) {
    return mmap(reinterpret_cast<void*>(address), size, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
}

class F103DacDma : public testing::Test {
  protected:
    void* bus = MAP_FAILED;
    void* ram = MAP_FAILED;
    nx_dma_memory_region_t region{sram, sram_size, NX_DMA_MEMORY_READ};
    nx_stm32f1_dac_dma_config_t config{&region, 1U, idle_code, true, 5U};
    nx_stm32f1_dac_dma_t owner{};
    const nx_dac_port_t dac{&nx_stm32f1_dac_dma_ops, &owner};
    const nx_dac_tx_port_t tx{&nx_stm32f1_dac_dma_tx_ops, &owner};
    nx_dac_tx_request_t request{};
    uint16_t* frames = nullptr;

    void SetUp() override {
        bus = map_at(mmio, mmio_size);
        ASSERT_EQ(bus, reinterpret_cast<void*>(mmio));
        ram = map_at(sram, sram_size);
        ASSERT_EQ(ram, reinterpret_cast<void*>(sram));
        now = 10U;
        update_at = latch_at = 0U;
        trigger_count = dma_count = 0U;
        refuse_dma_disable = false;
        dma_request_pending = hold_dma_ack = refuse_dac_reset_release = false;
        dma_vector = {0U, 0U, 0U, 7U};
        timer_vector = {0U, 0U, 0U, 9U};
        GPIOA->CRL = 0x44444444U;
        RCC->CR = RCC_CR_HSION | RCC_CR_HSIRDY;
        TIM6->ARR = UINT16_MAX;
        frames = static_cast<uint16_t*>(ram);
        frames[0] = first_code;
        frames[1] = final_code;
        nx_request_initialize(&request.base);
    }

    void TearDown() override {
        if (bus != MAP_FAILED) {
            EXPECT_EQ(0, munmap(bus, mmio_size));
        }
        if (ram != MAP_FAILED) {
            EXPECT_EQ(0, munmap(ram, sram_size));
        }
    }

    void Prepare() {
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_dac_dma_prepare(&owner, &config));
    }

    void Submit(size_t frame_count = 2U, nx_time_us_t lifetime = 1000U) {
        ASSERT_EQ(NX_SUCCESS, nx_dac_tx_prepare(&request, frames,
                                                frame_count * sizeof(*frames),
                                                rate, now + lifetime));
        ASSERT_EQ(NX_SUCCESS, nx_dac_tx_port_submit(&tx, &request));
        ASSERT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    }

    void Update() {
        const unsigned expected = trigger_count + 1U;
        for (unsigned step = 0U; step < 200U && trigger_count < expected;
             ++step)
            advance();
        ASSERT_EQ(expected, trigger_count);
    }

    void Irq() {
        ASSERT_NE(0U, dma_vector.enabled);
        ASSERT_NE(0U, dma_vector.pending);
        dma_vector.pending = 0U;
        dma_vector.active = 1U;
        nx_stm32f1_dac_dma_irq(&owner);
        dma_vector.active = 0U;
    }

    void Service(unsigned steps) {
        for (unsigned i = 0U; i < steps; ++i) {
            advance();
            nx_dac_tx_port_service(&tx);
        }
    }

    void ExpectSettled(nx_result_t result, size_t bytes) {
        nx_result_t actual{};
        size_t transferred{};
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&request.base, &actual, &transferred));
        EXPECT_EQ(result, actual);
        EXPECT_EQ(bytes, transferred);
        EXPECT_EQ(0U, DAC->CR & DAC_CR_DMAEN1);
        EXPECT_EQ(0U, TIM6->CR1 & TIM_CR1_CEN);
        EXPECT_EQ(0U, DMA2_Channel3->CCR & DMA_CCR_EN);
        EXPECT_EQ(0U, DMA2_Channel3->CMAR);
        EXPECT_EQ(0U, dma_status() & lane_events);
        EXPECT_EQ(0U, dma_vector.enabled);
        EXPECT_EQ(0U, dma_vector.pending);
    }
};

TEST_F(F103DacDma, StartsAtIdleAndSettlesOnlyAfterTheFinalDigitalLatch) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit());
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_EQ(idle_code, DAC->DHR12R1);
    EXPECT_EQ(0U, dma_count);
    EXPECT_EQ(2U, DMA2_Channel3->CNDTR);
    EXPECT_EQ(sram, DMA2_Channel3->CMAR);
    EXPECT_EQ(DAC_BASE + offsetof(DAC_TypeDef, DHR12R1), DMA2_Channel3->CPAR);
    constexpr uint32_t fields = DMA_CCR_MSIZE | DMA_CCR_PSIZE | DMA_CCR_MINC |
                                DMA_CCR_PINC | DMA_CCR_DIR | DMA_CCR_CIRC |
                                DMA_CCR_MEM2MEM | DMA_CCR_EN;
    EXPECT_EQ(DMA_CCR_MSIZE_0 | DMA_CCR_PSIZE_1 | DMA_CCR_MINC | DMA_CCR_DIR |
                  DMA_CCR_EN,
              DMA2_Channel3->CCR & fields);
    EXPECT_EQ(0U, TIM6->DIER);
    EXPECT_EQ(0U, timer_vector.enabled);

    ASSERT_NO_FATAL_FAILURE(Update());
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_EQ(first_code, DAC->DHR12R1);
    EXPECT_EQ(1U, DMA2_Channel3->CNDTR);
    ASSERT_NO_FATAL_FAILURE(Update());
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_EQ(final_code, DAC->DHR12R1);
    EXPECT_EQ(0U, DMA2_Channel3->CNDTR);
    EXPECT_NE(0U, DMA2_Channel3->CCR & DMA_CCR_EN);

    ASSERT_NO_FATAL_FAILURE(Irq());
    nx_dac_tx_port_service(&tx);
    EXPECT_NE(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_NE(final_code, DAC->DOR1);
    EXPECT_LT(nx_dac_tx_port_next_service(&tx), request.base.deadline);
    Service(200U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_SUCCESS, 2U * sizeof(*frames)));
    EXPECT_EQ(final_code, DAC->DOR1);
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_stop(&dac, now + 50U));
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_NE(0U, DAC->CR & DAC_CR_EN1);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
    EXPECT_EQ(0x44444444U, GPIOA->CRL);
    EXPECT_EQ(7U, dma_vector.priority);
}

TEST_F(F103DacDma, EqualIdleAndFinalCodeStillRequiresAnotherTrigger) {
    frames[0] = idle_code;
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit(1U));
    const unsigned before = trigger_count;
    ASSERT_NO_FATAL_FAILURE(Update());
    ASSERT_NO_FATAL_FAILURE(Irq());
    nx_dac_tx_port_service(&tx);
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_NE(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    Service(200U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_SUCCESS, sizeof(*frames)));
    EXPECT_GE(trigger_count, before + 2U);
}

TEST_F(F103DacDma, TransferErrorReturnsOnlyTheFetchedPrefixAndDrivesIdle) {
    frames[2] = 0x845U;
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit(3U));
    ASSERT_NO_FATAL_FAILURE(Update());
    ASSERT_NO_FATAL_FAILURE(Update());
    advance();
    ASSERT_EQ(first_code, DAC->DOR1);
    DMA2_Channel3->CCR &= ~static_cast<uint32_t>(DMA_CCR_EN);
    dma_status() |= DMA_ISR_GIF3 | DMA_ISR_TEIF3;
    dma_vector.pending = 1U;
    ASSERT_NO_FATAL_FAILURE(Irq());
    Service(200U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_ERROR_IO, 2U * sizeof(*frames)));
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_EQ(NX_SUCCESS, nx_dac_port_stop(&dac, now + 50U));
}

TEST_F(F103DacDma, RefusedWithdrawalKeepsTheBorrowUntilSafeStop) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit());
    ASSERT_NO_FATAL_FAILURE(Update());
    refuse_dma_disable = true;
    EXPECT_EQ(NX_SUCCESS, nx_dac_tx_port_cancel(&tx, &request));
    Service(1200U);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_NE(NX_SUCCESS, nx_dac_port_stop(&dac, now + 50U));
    EXPECT_NE(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
    EXPECT_NE(0U, RCC->AHBENR & RCC_AHBENR_DMA2EN);
    EXPECT_EQ(sram, DMA2_Channel3->CMAR);
    EXPECT_EQ(NX_ERROR_STATE,
              nx_dac_tx_prepare(&request, frames, 2U * sizeof(*frames), rate,
                                now + 1000U));
    refuse_dma_disable = false;
    Service(200U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_ERROR_CANCELLED, sizeof(*frames)));
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_EQ(NX_SUCCESS, nx_dac_port_stop(&dac, now + 50U));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
}

TEST_F(F103DacDma, ExhaustedGraceRetainsTheFetchedPrefixUntilDmaWithdraws) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    now = NX_DEADLINE_NEVER - 280U;
    ASSERT_NO_FATAL_FAILURE(Submit(2U, 270U));
    ASSERT_NO_FATAL_FAILURE(Update());
    refuse_dma_disable = true;
    ASSERT_EQ(NX_SUCCESS, nx_dac_tx_port_cancel(&tx, &request));
    nx_dac_tx_port_service(&tx);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(sram, DMA2_Channel3->CMAR);
    EXPECT_NE(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
    refuse_dma_disable = false;
    Service(16U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_ERROR_CANCELLED, sizeof(*frames)));
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_EQ(NX_SUCCESS, nx_dac_port_stop(&dac, now + 50U));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
}

TEST_F(F103DacDma, MissingTimePreventsReleaseBeforeTheLastPossibleLatch) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit());
    now = NX_DEADLINE_NEVER;
    nx_dac_tx_port_service(&tx);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(sram, DMA2_Channel3->CMAR);
    EXPECT_NE(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
}

TEST_F(F103DacDma, TimeoutDoesNotTellTheCallerThatAStalledFramePlayed) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit(1U, 60U));
    Service(200U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_ERROR_TIMEOUT, 0U));
    EXPECT_EQ(0U, dma_count);
    EXPECT_EQ(idle_code, DAC->DOR1);
}

TEST_F(F103DacDma, RejectsBadLengthAndMemoryWithoutStartingEitherEngine) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_EQ(NX_SUCCESS,
              nx_dac_tx_prepare(&request, frames, 1U, rate, now + 1000U));
    EXPECT_EQ(NX_ERROR_INVALID, nx_dac_tx_port_submit(&tx, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    const uint16_t stack_frame = 0U;
    ASSERT_EQ(NX_SUCCESS,
              nx_dac_tx_prepare(&request, &stack_frame, sizeof(stack_frame),
                                rate, now + 1000U));
    EXPECT_EQ(NX_ERROR_PERMISSION, nx_dac_tx_port_submit(&tx, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(0U, DAC->CR);
    EXPECT_EQ(0U, TIM6->CR1);
    EXPECT_EQ(0U, DMA2_Channel3->CCR);
    EXPECT_EQ(0U, DMA2_Channel3->CMAR);
    EXPECT_EQ(0U, dma_vector.enabled);
}

TEST_F(F103DacDma, DoesNotCaptureTheForeignVectorOrClearAnotherDmaLane) {
    RCC->AHBENR = RCC_AHBENR_DMA2EN;
    dma_status() = DMA_ISR_GIF4 | DMA_ISR_TCIF4;
    DMA2_Channel4->CNDTR = 17U;
    dma_vector.pending = 1U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_dac_dma_prepare(&owner, &config));
    EXPECT_EQ(0x44444444U, GPIOA->CRL);
    EXPECT_EQ(1U, dma_vector.pending);
    dma_vector.pending = 0U;
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit());
    EXPECT_EQ(NX_SUCCESS, nx_dac_tx_port_cancel(&tx, &request));
    Service(200U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_ERROR_CANCELLED, 0U));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
    EXPECT_EQ(DMA_ISR_GIF4 | DMA_ISR_TCIF4, dma_status());
    EXPECT_EQ(17U, DMA2_Channel4->CNDTR);
    EXPECT_NE(0U, RCC->AHBENR & RCC_AHBENR_DMA2EN);
}

TEST_F(F103DacDma, ATriggerAfterTerminalDmaCannotReadTheNextRequest) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit(1U));
    ASSERT_NO_FATAL_FAILURE(Update());
    ASSERT_NE(0U, dma_status() & DMA_ISR_TCIF3);
    ASSERT_NO_FATAL_FAILURE(Update());
    ASSERT_TRUE(dma_request_pending);
    ASSERT_EQ(0U, DMA2_Channel3->CNDTR);

    ASSERT_NO_FATAL_FAILURE(Irq());
    Service(240U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_SUCCESS, sizeof(*frames)));
    EXPECT_EQ(first_code, DAC->DOR1);

    frames[0] = final_code;
    const unsigned before = trigger_count;
    ASSERT_NO_FATAL_FAILURE(Submit());
    EXPECT_EQ(before, trigger_count);
    EXPECT_EQ(2U, DMA2_Channel3->CNDTR);
    EXPECT_EQ(0U, dma_count);
    EXPECT_EQ(idle_code, DAC->DHR12R1);
    EXPECT_EQ(idle_code, DAC->DOR1);
    EXPECT_EQ(0U, DAC->CR & DAC_CR_EN2);
}

TEST_F(F103DacDma, AnUnacknowledgedTriggerCannotCrossCloseAndReopen) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit());
    hold_dma_ack = true;
    ASSERT_NO_FATAL_FAILURE(Update());
    ASSERT_TRUE(dma_request_pending);
    ASSERT_EQ(NX_SUCCESS, nx_dac_tx_port_cancel(&tx, &request));
    Service(240U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_ERROR_CANCELLED, 0U));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
    EXPECT_EQ(0U, RCC->APB1ENR & RCC_APB1ENR_DACEN);

    ASSERT_NO_FATAL_FAILURE(Prepare());
    hold_dma_ack = false;
    frames[0] = final_code;
    const unsigned before = trigger_count;
    ASSERT_NO_FATAL_FAILURE(Submit());
    EXPECT_EQ(before, trigger_count);
    EXPECT_EQ(2U, DMA2_Channel3->CNDTR);
    EXPECT_EQ(0U, dma_count);
    EXPECT_EQ(idle_code, DAC->DHR12R1);
    EXPECT_EQ(idle_code, DAC->DOR1);
}

TEST_F(F103DacDma, FailedRestartKeepsTheNextRequestBorrowedWithoutArmingDma) {
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Submit());
    hold_dma_ack = true;
    ASSERT_NO_FATAL_FAILURE(Update());
    ASSERT_TRUE(dma_request_pending);
    ASSERT_EQ(2U, DMA2_Channel3->CNDTR);

    ASSERT_EQ(NX_SUCCESS, nx_dac_tx_port_cancel(&tx, &request));
    Service(240U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_ERROR_CANCELLED, 0U));
    EXPECT_EQ(idle_code, DAC->DOR1);

    hold_dma_ack = false;
    refuse_dac_reset_release = true;
    ASSERT_EQ(NX_SUCCESS,
              nx_dac_tx_prepare(&request, frames, 2U * sizeof(*frames), rate,
                                now + 1000U));
    ASSERT_EQ(NX_SUCCESS, nx_dac_tx_port_submit(&tx, &request));
    Service(1200U);
    ASSERT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_NE(0U, RCC->APB1RSTR & RCC_APB1RSTR_DACRST);
    EXPECT_EQ(0U, DAC->CR & (DAC_CR_EN1 | DAC_CR_EN2 | DAC_CR_DMAEN1));
    EXPECT_EQ(0U, TIM6->CR1 & TIM_CR1_CEN);
    EXPECT_EQ(0U, DMA2_Channel3->CCR & DMA_CCR_EN);
    EXPECT_EQ(0U, DMA2_Channel3->CMAR);
    EXPECT_NE(NX_SUCCESS, nx_stm32f1_dac_dma_close(&owner));
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_DACEN);
    EXPECT_NE(0U, RCC->AHBENR & RCC_AHBENR_DMA2EN);

    refuse_dac_reset_release = false;
    Service(240U);
    ASSERT_NO_FATAL_FAILURE(ExpectSettled(NX_ERROR_IO, 0U));
    EXPECT_EQ(0U, RCC->APB1RSTR & RCC_APB1RSTR_DACRST);
    EXPECT_EQ(idle_code, DAC->DOR1);
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_stop(&dac, now + 50U));
    ASSERT_NO_FATAL_FAILURE(Submit());
    EXPECT_EQ(2U, DMA2_Channel3->CNDTR);
    EXPECT_EQ(0U, dma_count);
}
} /* namespace */

extern "C" bool nx_stm32f1_system_live(void) {
    return true;
}

extern "C" nx_time_us_t nx_time_now_us(void) {
    if (now != NX_DEADLINE_NEVER)
        advance();
    return now;
}

extern "C" void f1_dac_dma_model_write(volatile uint32_t* reg, uint32_t value) {
    if (reg == &DMA2->IFCR) {
        constexpr uint32_t clears =
            DMA_IFCR_CTCIF3 | DMA_IFCR_CHTIF3 | DMA_IFCR_CTEIF3;
        /* ES0340 section 2.4.1 requires individual flags on an active lane. */
        const uint32_t allowed =
            clears |
            ((DMA2_Channel3->CCR & DMA_CCR_EN) == 0U ? DMA_IFCR_CGIF3 : 0U);
        EXPECT_EQ(0U, value & ~allowed);
        dma_status() &= ~value;
        if ((value & DMA_IFCR_CGIF3) != 0U)
            dma_status() &= ~lane_events;
        if ((dma_status() & lane_events) == 0U)
            dma_status() &= ~static_cast<uint32_t>(DMA_ISR_GIF3);
        return;
    }
    if (reg == &DMA2_Channel3->CCR && (DMA2_Channel3->CCR & DMA_CCR_EN) != 0U &&
        (value & DMA_CCR_EN) == 0U && refuse_dma_disable)
        return;
    if (reg == &DMA2_Channel3->CMAR) {
        EXPECT_EQ(0U, DMA2_Channel3->CCR & DMA_CCR_EN);
        dma_count = value != 0U ? 0U : dma_count;
    }
    if (reg == &TIM6->CR1) {
        const bool was_enabled = (TIM6->CR1 & TIM_CR1_CEN) != 0U;
        const bool enabled = (value & TIM_CR1_CEN) != 0U;
        if (enabled && !was_enabled) {
            update_at = now + period();
            if ((TIM6->CR2 & TIM_CR2_MMS) == TIM_CR2_MMS_0)
                trigger();
        }
        if (!enabled)
            update_at = 0U;
    }
    if (reg == &TIM6->EGR && (value & TIM_EGR_UG) != 0U) {
        TIM6->CNT = 0U;
        const uint32_t master = TIM6->CR2 & TIM_CR2_MMS;
        if (master == 0U ||
            (master == TIM_CR2_MMS_1 && (TIM6->CR1 & TIM_CR1_UDIS) == 0U))
            trigger();
        if ((TIM6->CR1 & (TIM_CR1_URS | TIM_CR1_UDIS)) == 0U)
            TIM6->SR |= TIM_SR_UIF;
        return;
    }
    if (reg == &RCC->APB1RSTR && (value & RCC_APB1RSTR_TIM6RST) != 0U) {
        *TIM6 = {};
        TIM6->ARR = UINT16_MAX;
        update_at = 0U;
    }
    if (reg == &RCC->APB1RSTR) {
        const bool resetting = (value & RCC_APB1RSTR_DACRST) != 0U;
        if (!resetting && (RCC->APB1RSTR & RCC_APB1RSTR_DACRST) != 0U &&
            refuse_dac_reset_release)
            return;
        if (resetting) {
            *DAC = {};
            latch_at = 0U;
            dma_request_pending = false;
        }
    }
    if ((RCC->APB1RSTR & RCC_APB1RSTR_DACRST) != 0U &&
        (reg == &DAC->CR || reg == &DAC->DHR12R1))
        return;
    if (reg == &DAC->DHR12R1 && (DAC->CR & DAC_CR_TEN1) == 0U)
        set_output(value);
    *reg = value;
    /* Gate changes can make a surviving request eligible. The reference
     * manual gives no guarantee that gating discards the outstanding event. */
    if (reg == &DAC->CR || reg == &DMA2_Channel3->CCR)
        acknowledge_dma_request();
}

extern "C" uint32_t f1_dac_dma_model_irq_enabled(IRQn_Type irq) {
    return vector(irq).enabled;
}
extern "C" uint32_t f1_dac_dma_model_irq_pending(IRQn_Type irq) {
    return vector(irq).pending;
}
extern "C" uint32_t f1_dac_dma_model_irq_active(IRQn_Type irq) {
    return vector(irq).active;
}
extern "C" uint32_t f1_dac_dma_model_irq_priority(IRQn_Type irq) {
    return vector(irq).priority;
}
extern "C" void f1_dac_dma_model_irq_set_priority(IRQn_Type irq,
                                                  uint32_t priority) {
    vector(irq).priority = priority;
}
extern "C" void f1_dac_dma_model_irq_enable(IRQn_Type irq) {
    EXPECT_EQ(DMA2_Channel3_IRQn, irq);
    vector(irq).enabled = 1U;
}
extern "C" void f1_dac_dma_model_irq_disable(IRQn_Type irq) {
    vector(irq).enabled = 0U;
}
extern "C" void f1_dac_dma_model_irq_clear(IRQn_Type irq) {
    vector(irq).pending = 0U;
}
