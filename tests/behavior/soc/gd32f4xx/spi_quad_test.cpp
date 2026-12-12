/**
 * \file spi_quad_test.cpp
 * \brief Exercise real GD32F470 SPI5 SPL accesses and serialized GPIO CS.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/spi_quad/quad.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "nexus/arch/arch.h"
}
#include <gtest/gtest.h>
namespace {
constexpr uint32_t quad_base = SPI5, quad_gpio = GPIOG, quad_cs = GPIO_PIN_8;
constexpr uint32_t quad_clock = 16000000U, single_mode = 0U;
constexpr auto quad_reset = RCU_SPI5RST;
constexpr uint32_t quad_reset_bit = RCU_APB2RST_SPI5RST,
                   quad_gate_bit = RCU_APB2EN_SPI5EN;
void enable_banks() {
    RCU_AHB1EN = RCU_AHB1EN_PGEN;
}
void check_pad_mode(uint32_t) {
    EXPECT_EQ(GPIO_CTL(GPIOG) & UINT32_C(0x3ff30000), UINT32_C(0x2aa10000));
}
} /* namespace */
#include "../gd32/spi_quad_cases.hpp"
namespace {
TEST_F(Quad, ForeignPadAndGateStayUntouchedAndSavedFieldsReturn) {
    RCU_APB2EN = RCU_APB2EN_SPI5EN;
    EXPECT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_ERROR_BUSY);
    EXPECT_EQ(hw.resets, 0U);
    RCU_APB2EN = 0;
    GPIO_OSPD(GPIOG) = 0x11115555U;
    GPIO_AFSEL1(GPIOG) = 0xabcdef12U;
    GPIO_OMODE(GPIOG) = GPIO_PIN_9 | GPIO_PIN_8;
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    GPIO_AFSEL1(GPIOG) ^= UINT32_C(2) << 8;
    EXPECT_EQ(nx_gd_quad_close(&owner), NX_ERROR_BUSY);
    GPIO_AFSEL1(GPIOG) ^= UINT32_C(2) << 8;
    ASSERT_EQ(nx_gd_quad_close(&owner), NX_SUCCESS);
    EXPECT_EQ(GPIO_OSPD(GPIOG), 0x11115555U);
    EXPECT_EQ(GPIO_AFSEL1(GPIOG), 0xabcdef12U);
    EXPECT_EQ(GPIO_OMODE(GPIOG), GPIO_PIN_9 | GPIO_PIN_8);
    EXPECT_NE(RCU_AHB1EN & RCU_AHB1EN_PGEN, 0U);
}
} /* namespace */
