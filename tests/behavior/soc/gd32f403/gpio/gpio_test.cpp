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
std::array<std::array<uint32_t, 16>, 7> banks;
auto& port = banks[5];
uint32_t resets;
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
    for (auto& data : banks) {
        if (data[4] != 0U) {
            if (commands++ == 0U)
                mode_at_first_command = data[0];
            if (!deny_bop) {
                data[3] = (data[3] | (data[4] & 0xffffU)) & ~(data[4] >> 16U);
            }
            data[4] = 0U;
        }
        if (data[5]) {
            if (!deny_bop)
                data[3] &= ~data[5];
            data[5] = 0U;
        }
    }
    if (block_release)
        gate |= RCU_APB2EN_PFEN;
    if (deny_gate)
        gate &= ~static_cast<uint32_t>(RCU_APB2EN_PFEN);
}

class Gd403Gpio : public ::testing::Test {
  protected:
    nx_gd403_gpio_state_t state{};
    nx_gd403_gpio_config_t conf{GPIOF, GPIO_PIN_0, GPIO_PIN_0,
                                GPIO_MODE_OUT_PP};
    nx_gpio_port_t face{&nx_gd403_gpio_ops, &state};

    void SetUp() override {
        banks = {};
        resets = 0;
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
    if (address == RCU + 0x0cU)
        return &resets;
    if (address >= GPIOA && address < GPIOG + 64U) {
        const auto idx = (address - GPIOA) / (GPIOB - GPIOA);
        const auto offset = (address - GPIOA) % (GPIOB - GPIOA);
        if (offset < 64U && offset % 4 == 0) {
            ++port_reads;
            EXPECT_NE(gate & (RCU_APB2EN_PAEN << idx), 0U);
            return &banks[idx][offset / 4];
        }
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
    conf.registers = GPIOA + 4U;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_INVALID);
    conf.registers = GPIOF;
    conf.mask = GPIO_PIN_1 | GPIO_PIN_0;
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

TEST_F(Gd403Gpio, TwoPadsShareOneGateUntilLastOwnerRestoresBothHalves) {
    nx_gd403_gpio_state_t other{}, collision{};
    nx_gd403_gpio_input_config_t input{GPIOF, GPIO_PIN_13, GPIO_MODE_IPU};
    nx_gpio_port_t in{&nx_gd403_gpio_input_ops, &other};
    port[1] = 0x47653210U;
    ASSERT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_SUCCESS);
    ASSERT_EQ(nx_gd403_gpio_input_prepare(&other, &input), NX_SUCCESS);
    EXPECT_EQ(nx_gd403_gpio_input_prepare(&collision, &input), NX_ERROR_BUSY);
    EXPECT_EQ(port[1], 0x47853210U);
    EXPECT_EQ(port[3] & GPIO_PIN_13, GPIO_PIN_13);
    uint32_t value = 0;
    port[2] = 0xffff;
    ASSERT_EQ(nx_gpio_port_read(&in, &value), NX_SUCCESS);
    EXPECT_EQ(value, GPIO_PIN_13);
    EXPECT_EQ(nx_gpio_port_write(&in, GPIO_PIN_13, 0), NX_ERROR_UNSUPPORTED);
    ASSERT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
    EXPECT_NE(gate & RCU_APB2EN_PFEN, 0U);
    ASSERT_EQ(nx_gd403_gpio_close(&other), NX_SUCCESS);
    EXPECT_EQ(gate, 0x08U);
    EXPECT_EQ(port[1], 0x47653210U);
    EXPECT_EQ(port[3], 0x20U);
}
TEST_F(Gd403Gpio,
       PulldownAndFloatingInputsRetainNeighborLatchAndRestoreTheirOwnBit) {
    for (auto pull : {GPIO_MODE_IPD, GPIO_MODE_IN_FLOATING}) {
        nx_gd403_gpio_input_config_t input{GPIOD, GPIO_PIN_15, pull};
        banks[3][1] = 0xaf123456;
        banks[3][3] = 0xc000;
        ASSERT_EQ(nx_gd403_gpio_input_prepare(&state, &input), NX_SUCCESS);
        EXPECT_EQ(banks[3][1] >> 28, static_cast<uint32_t>(pull & 15U));
        EXPECT_EQ(banks[3][3], pull == GPIO_MODE_IPD ? 0x4000U : 0xc000U);
        ASSERT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
        EXPECT_EQ(banks[3][1], 0xaf123456U);
        EXPECT_EQ(banks[3][3], 0xc000U);
    }
}
TEST_F(Gd403Gpio, OpenDrainPreloadsReleaseOnlyAfterDisablingPushPull) {
    conf.output_type = GPIO_MODE_OUT_OD;
    port[0] = (port[0] & ~15U) | GPIO_OSPEED_50MHZ;
    const uint32_t prior_mode = port[0];
    ASSERT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_SUCCESS);
    EXPECT_EQ(mode_at_first_command & 15U, GPIO_MODE_IN_FLOATING);
    EXPECT_EQ(port[0] & 15U, (GPIO_MODE_OUT_OD & 15U) | GPIO_OSPEED_50MHZ);
    EXPECT_EQ(port[3] & GPIO_PIN_0, GPIO_PIN_0);
    EXPECT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
    EXPECT_EQ(port[0], prior_mode);
    EXPECT_EQ(port[3] & GPIO_PIN_0, 0U);
}

TEST_F(Gd403Gpio, RejectsResetBeforePinAccessAndSupportsAllSevenBanks) {
    resets = RCU_APB2RST_PFRST;
    EXPECT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_ERROR_BUSY);
    EXPECT_EQ(port_reads, 0U);
    resets = 0;
    for (unsigned i = 0; i < 7; ++i) {
        nx_gd403_gpio_config_t c{GPIOA + (GPIOB - GPIOA) * i, GPIO_PIN_15,
                                 GPIO_PIN_15, GPIO_MODE_OUT_PP};
        ASSERT_EQ(nx_gd403_gpio_prepare(&state, &c), NX_SUCCESS);
        EXPECT_NE(gate & (RCU_APB2EN_PAEN << i), 0U);
        EXPECT_EQ(banks[i][1] >> 28, GPIO_OSPEED_2MHZ);
        EXPECT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
    }
}

TEST_F(Gd403Gpio, PlatformHoldsOnlySelectedBanksUntilLivePadClaimsClose) {
    gate |= RCU_APB2EN_PAEN;
    ASSERT_EQ(nx_gd403_gpio_banks_acquire(), NX_SUCCESS);
    EXPECT_TRUE(nx_gd403_gpio_banks_held());
    EXPECT_EQ(gate, RCU_APB2EN_PAEN | RCU_APB2EN_PBEN | RCU_APB2EN_PFEN);
    ASSERT_EQ(nx_gd403_gpio_prepare(&state, &conf), NX_SUCCESS);
    EXPECT_EQ(nx_gd403_gpio_banks_release(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd403_gpio_close(&state), NX_SUCCESS);
    EXPECT_NE(gate & RCU_APB2EN_PFEN, 0U);
    block_release = true;
    EXPECT_EQ(nx_gd403_gpio_banks_release(), NX_ERROR_IO);
    EXPECT_TRUE(nx_gd403_gpio_banks_held());
    block_release = false;
    EXPECT_EQ(nx_gd403_gpio_banks_release(), NX_SUCCESS);
    EXPECT_FALSE(nx_gd403_gpio_banks_held());
    EXPECT_EQ(gate, RCU_APB2EN_PAEN | RCU_APB2EN_PBEN);
}
