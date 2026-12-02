/**
 * \file spi_quad_test.cpp
 * \brief F403 SPI0 default AFIO and per-phase PA2–PA7 directions.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/spi_quad/quad.h"
#include "gd32f403_exti.h"
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "gpio.h"
#include "nexus/arch/arch.h"
}
#include <gtest/gtest.h>
namespace {
constexpr uint32_t quad_base = SPI0, quad_gpio = GPIOA, quad_cs = GPIO_PIN_4;
constexpr uint32_t quad_clock = 8000000U, single_mode = SPI_QCTL_IO23_DRV;
constexpr auto quad_reset = RCU_SPI0RST;
constexpr uint32_t quad_reset_bit = RCU_APB2RST_SPI0RST,
                   quad_gate_bit = RCU_APB2EN_SPI0EN;
void enable_banks() {
    RCU_APB2EN = RCU_APB2EN_PAEN | RCU_APB2EN_AFEN;
    GPIO_CTL0(GPIOA) = UINT32_C(0x44444444);
}
void check_pad_mode(uint32_t mode) {
    const uint32_t expected = mode == SPI_QCTL_QMOD ? UINT32_C(0x99919900)
                              : mode == SPI_QCTL_IO23_DRV
                                  ? UINT32_C(0x94919900)
                                  : UINT32_C(0x44914400);
    EXPECT_EQ(GPIO_CTL0(GPIOA) & UINT32_C(0xffffff00), expected);
}
} /* namespace */
#include "../../gd32/spi_quad_cases.hpp"
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t) {
}
namespace {
TEST_F(Quad, DefaultMappingAndUndrivenUnlockedPadsAreRequired) {
    AFIO_PCF0 = AFIO_PCF0_SPI0_REMAP;
    EXPECT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_ERROR_BUSY);
    AFIO_PCF0 = 0;
    GPIO_LOCK(GPIOA) = GPIO_LOCK_LKK | GPIO_PIN_6;
    EXPECT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_ERROR_BUSY);
    GPIO_LOCK(GPIOA) = 0;
    GPIO_CTL0(GPIOA) = UINT32_C(0x44944444);
    EXPECT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_ERROR_BUSY);
    EXPECT_EQ(hw.resets, 0U);
    GPIO_CTL0(GPIOA) = UINT32_C(0x488440a1);
    EXPECT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    GPIO_CTL0(GPIOA) ^= UINT32_C(2) << 8;
    EXPECT_EQ(nx_gd_quad_close(&owner), NX_ERROR_BUSY);
    GPIO_CTL0(GPIOA) ^= UINT32_C(2) << 8;
    EXPECT_EQ(nx_gd_quad_close(&owner), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL0(GPIOA), UINT32_C(0x488440a1));
    EXPECT_EQ(RCU_APB2EN, RCU_APB2EN_PAEN | RCU_APB2EN_AFEN);
}
TEST_F(Quad, AnUnownedDirectionCannotBeConsumedByReleaseOrRecovery) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    const uint32_t owned = GPIO_CTL0(GPIOA);
    GPIO_CTL0(GPIOA) = UINT32_C(0x94919944);
    EXPECT_EQ(nx_gd_quad_close(&owner), NX_ERROR_BUSY);
    EXPECT_EQ(nx_spi_multiline_recover(&port), NX_ERROR_IO);
    EXPECT_EQ(GPIO_CTL0(GPIOA), UINT32_C(0x94919944));
    GPIO_CTL0(GPIOA) = owned;
    EXPECT_EQ(nx_spi_multiline_recover(&port), NX_SUCCESS);
}
TEST_F(Quad, AfioRegistersAreExcludedFromUserBuffers) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    const uint8_t lanes[]{4};
    const nx_spi_segment_t phase{nullptr, reinterpret_cast<void*>(AFIO), 1, 0};
    EXPECT_EQ(run(&phase, lanes, 1), NX_ERROR_INVALID);
    EXPECT_EQ(hw.assertions, 0U);
}
TEST_F(Quad, BorrowedAfioAndPortReturnAfterTheLastExternalSource) {
    RCU_APB2EN = RCU_APB2EN_PBEN;
    EXTI_INTEN = 2;
    ASSERT_EQ(nx_gd403_gpio_banks_acquire(), NX_SUCCESS);
    ASSERT_EQ(RCU_APB2EN, RCU_APB2EN_PBEN | RCU_APB2EN_PAEN | RCU_APB2EN_AFEN);
    EXTI_EVEN = 16;
    EXPECT_EQ(nx_gd403_gpio_banks_release(), NX_ERROR_BUSY);
    EXPECT_TRUE(nx_gd403_gpio_banks_held());
    EXTI_EVEN = 0;
    AFIO_PCF0 = AFIO_PCF0_SPI0_REMAP;
    EXPECT_EQ(nx_gd403_gpio_banks_release(), NX_ERROR_BUSY);
    AFIO_PCF0 = 0;
    EXPECT_EQ(nx_gd403_gpio_banks_release(), NX_SUCCESS);
    EXPECT_EQ(RCU_APB2EN, RCU_APB2EN_PBEN);
    enable_banks();
    ASSERT_EQ(nx_gd403_gpio_banks_acquire(), NX_SUCCESS);
    ASSERT_EQ(nx_gd403_gpio_banks_release(), NX_SUCCESS);
    EXPECT_EQ(RCU_APB2EN, RCU_APB2EN_PAEN | RCU_APB2EN_AFEN);
}
} /* namespace */
