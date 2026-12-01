/**
 * \file            gpio_test.cpp
 * \brief           F403 PF0 lifecycle using the actual driver and vendor SPL
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gpio.h"
#include "gpio_model.h"
#include "nexus/arch/arch.h"
#include <array>
#include <gtest/gtest.h>

namespace {
std::array<uint32_t, 16> port;
uint32_t gate;
uint32_t sink;
bool deny_bop;
bool deny_gate;
bool block_release;
bool isr;
bool privileged;
unsigned mask_depth;
unsigned port_reads;
uint32_t mode_at_first_command;
unsigned commands;

void settle() {
    if (port[4] != 0U) {
        if (commands++ == 0U)
            mode_at_first_command = port[0];
        if (!deny_bop) {
            port[3] = (port[3] | (port[4] & 0xffffU)) & ~(port[4] >> 16U);
        }
        port[4] = 0U;
    }
    if (block_release)
        gate |= RCU_APB2EN_PFEN;
    if (deny_gate)
        gate &= ~static_cast<uint32_t>(RCU_APB2EN_PFEN);
}

class Gd403Gpio : public ::testing::Test {
  protected:
    nx_gd403_gpio_state_t state{};
    nx_gd403_gpio_config_t conf{GPIOF, GPIO_PIN_0, GPIO_PIN_0};
    nx_gpio_port_t face{&nx_gd403_gpio_ops, &state};

    void SetUp() override {
        port = {};
        port[0] = 0x12345674U;
        port[3] = 0x20U;
        gate = 0x08U;
        deny_bop = deny_gate = block_release = isr = false;
        mode_at_first_command = commands = 0U;
        privileged = true;
        mask_depth = port_reads = 0U;
        sink = 0U;
    }
};
} /* namespace */

extern "C" volatile uint32_t* nx_gd403_test_register(uint32_t address) {
    settle();
    if (address == RCU + 0x18U)
        return &gate;
    if (address >= GPIOF && address < GPIOF + 64U && address % 4U == 0U) {
        ++port_reads;
        EXPECT_NE(gate & RCU_APB2EN_PFEN, 0U);
        return &port[(address - GPIOF) / 4U];
    }
    ADD_FAILURE() << "Unexpected MMIO " << address;
    return &sink;
}

extern "C" bool nx_arch_is_privileged(void) {
    return privileged;
}
extern "C" bool nx_arch_in_isr(void) {
    return isr;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return mask_depth != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {mask_depth++};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t previous) {
    mask_depth = previous.value;
}
extern "C" void nx_arch_dsb(void) {
    settle();
}

TEST_F(Gd403Gpio, AdmissionRejectsInvalidRoutesAndCallingContextsWithoutMmio) {
    conf.registers = GPIOA;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_INVALID);
    conf.registers = GPIOF;
    conf.mask = GPIO_PIN_1;
    EXPECT_EQ(nx_gd403_gpio_admit(&state, &conf), NX_ERROR_INVALID);
    conf.mask = GPIO_PIN_0;
    conf.initial = GPIO_PIN_1;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_INVALID);
    conf.initial = 0U;
    isr = true;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_CONTEXT);
    isr = false;
    privileged = false;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_CONTEXT);
    EXPECT_EQ(port_reads, 0U);
    EXPECT_EQ(gate, 0x08U);
    EXPECT_EQ(state.config, nullptr);
}

TEST_F(Gd403Gpio, RestoresPinAndGateAndMasksEveryPublicOperation) {
    ASSERT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_SUCCESS);
    EXPECT_EQ(port[0], 0x12345672U);
    EXPECT_EQ(mode_at_first_command, 0x12345674U);
    EXPECT_EQ(port[3], 0x21U);
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_BUSY);
    uint32_t value = 0U;
    port[2] = 0x21U;
    EXPECT_EQ(nx_gpio_port_read(&face, &value), NX_SUCCESS);
    EXPECT_EQ(value, 1U);
    EXPECT_EQ(nx_gpio_port_write(&face, 2U, 0U), NX_ERROR_PERMISSION);
    EXPECT_EQ(nx_gpio_port_write(&face, 1U, 1U), NX_ERROR_INVALID);
    EXPECT_EQ(nx_gpio_port_toggle(&face, 2U), NX_ERROR_PERMISSION);
    EXPECT_EQ(nx_gpio_port_toggle(&face, 1U), NX_SUCCESS);
    settle();
    EXPECT_EQ(port[3], 0x20U);
    EXPECT_EQ(nx_gpio_port_write(&face, 1U, 0U), NX_SUCCESS);
    ASSERT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
    EXPECT_EQ(port[0], 0x12345674U);
    EXPECT_EQ(port[3], 0x20U);
    EXPECT_EQ(gate, 0x08U);
    EXPECT_EQ(mask_depth, 0U);
    EXPECT_EQ(nx_gpio_port_write(&face, 1U, 0U), NX_ERROR_STATE);
    EXPECT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
}

TEST_F(Gd403Gpio, PreservesLiveBankAndExistingOutputSlew) {
    gate |= RCU_APB2EN_PFEN;
    port[0] = 0x1234567bU;
    port[15] = 0xb1U;
    ASSERT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_SUCCESS);
    EXPECT_EQ(port[0], 0x12345673U);
    EXPECT_EQ(port[15], 0xb1U);
    port[0] ^= 0x100U;
    ASSERT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
    EXPECT_EQ(port[0], 0x1234577bU);
    EXPECT_EQ(gate, 0x08U | RCU_APB2EN_PFEN);
}

TEST_F(Gd403Gpio, DeniedClockAndLockedPinDoNotLeaveEnabledBank) {
    deny_gate = true;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_IO);
    EXPECT_EQ(port_reads, 0U);
    ASSERT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
    deny_gate = false;
    port[6] = GPIO_LOCK_LKK | 1U;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_BUSY);
    EXPECT_EQ(port[0], 0x12345674U);
    EXPECT_EQ(gate, 0x08U);
}

TEST_F(Gd403Gpio, FailedReadbackRetainsReceiptButDeniesPortUntilCloseSucceeds) {
    deny_bop = true;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_IO);
    EXPECT_EQ(nx_gpio_port_write(&face, 1U, 0U), NX_ERROR_STATE);
    ASSERT_NE(state.config, nullptr);
    deny_bop = false;
    port[6] = GPIO_LOCK_LKK | 1U;
    EXPECT_EQ(nx_gd403_gpio_close(&state), NX_ERROR_BUSY);
    port[6] = 0U;
    block_release = true;
    EXPECT_EQ(nx_gd403_gpio_close(&state), NX_ERROR_IO);
    ASSERT_NE(state.config, nullptr);
    block_release = false;
    ASSERT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
    EXPECT_EQ(state.config, nullptr);
    EXPECT_EQ(port[0], 0x12345674U);
    EXPECT_EQ(gate, 0x08U);
}
