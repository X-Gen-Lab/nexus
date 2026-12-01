/**
 * \file            nand_test.cpp
 * \brief           Exact MB672 D06 NAND read and withdrawal contract.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/fsmc/nand.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include <array>
#include <gtest/gtest.h>
#include <iterator>

FSMC_Bank1_TypeDef f1_fsmc_registers{};
FSMC_Bank2_3_TypeDef f1_nand_registers{};
GPIO_TypeDef f1_fsmc_gpios[4]{};
RCC_TypeDef f1_fsmc_rcc{};

namespace {
constexpr uintptr_t data_address = 0x70000000U;
constexpr uintptr_t command_address = 0x70010000U;
constexpr uintptr_t latch_address = 0x70020000U;
constexpr uint32_t ready_pin = 1U << 6U;

struct Write {
    uintptr_t address;
    uint8_t value;
    bool operator==(const Write& other) const {
        return address == other.address && value == other.value;
    }
};

std::array<Write, 16U> bus_writes{};
size_t write_count;
size_t read_count;
nx_time_us_t now;
bool automatic_clock;
uint8_t command;
uint8_t device_id;
size_t id_index;

/* PD6 observes R/B. PD7 is NCE2. Keep all sibling chip selects inactive. */
constexpr nx_stm32f1_fsmc_pin_t pins[] = {
    {&f1_fsmc_gpios[0], 0U, false},  {&f1_fsmc_gpios[0], 1U, false},
    {&f1_fsmc_gpios[0], 4U, false},  {&f1_fsmc_gpios[0], 5U, false},
    {&f1_fsmc_gpios[0], 6U, false},  {&f1_fsmc_gpios[0], 7U, false},
    {&f1_fsmc_gpios[0], 11U, false}, {&f1_fsmc_gpios[0], 12U, false},
    {&f1_fsmc_gpios[0], 14U, false}, {&f1_fsmc_gpios[0], 15U, false},
    {&f1_fsmc_gpios[1], 7U, false},  {&f1_fsmc_gpios[1], 8U, false},
    {&f1_fsmc_gpios[1], 9U, false},  {&f1_fsmc_gpios[1], 10U, false},
    {&f1_fsmc_gpios[3], 9U, true},   {&f1_fsmc_gpios[3], 10U, true},
    {&f1_fsmc_gpios[3], 12U, true}};
} /* namespace */

extern "C" void f1_fsmc_write(volatile uint32_t* reg, uint32_t value) {
    for (auto& gpio : f1_fsmc_gpios) {
        if (reg == &gpio.BSRR) {
            gpio.ODR = (gpio.ODR | (value & 0xffffU)) & ~(value >> 16U);
            return;
        }
    }
    *reg = value;
}

extern "C" void f1_nand_write8(uintptr_t address, uint8_t value) {
    ASSERT_LT(write_count, bus_writes.size());
    bus_writes[write_count++] = {address, value};
    if (address == command_address) {
        command = value;
        id_index = 0U;
    }
}

extern "C" uint8_t f1_nand_read8(uintptr_t address) {
    EXPECT_EQ(data_address, address);
    if (command == 0x90U) {
        EXPECT_LT(id_index, 2U);
        return id_index++ == 0U ? 0x20U : device_id;
    }
    if (command == 0x70U) {
        return (f1_fsmc_gpios[0].IDR & ready_pin) != 0U ? 0xc0U : 0x80U;
    }
    EXPECT_TRUE(command == 0x00U || command == 0x50U);
    return static_cast<uint8_t>(read_count++);
}

extern "C" bool f1_fsmc_irq_idle(void) {
    return true;
}

extern "C" bool nx_stm32f1_system_live(void) {
    return true;
}

extern "C" bool nx_arch_is_privileged(void) {
    return true;
}

extern "C" bool nx_arch_in_isr(void) {
    return false;
}

extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}

extern "C" void nx_arch_dsb(void) {
}

extern "C" nx_time_us_t nx_time_now_us(void) {
    return automatic_clock ? now++ : now;
}

extern "C" uint32_t HAL_GetTick(void) {
    ADD_FAILURE() << "Raw NAND access must not use the vendor ECC clock";
    return 0U;
}

class F1Nand : public testing::Test {
  protected:
    nx_stm32f1_fsmc_nand_t state{};
    nx_stm32f1_fsmc_nand_config_t config{};
    const nx_nand_port_t port{&nx_stm32f1_fsmc_nand_ops, &state};

    void SetUp() override {
        f1_fsmc_registers = {};
        f1_nand_registers = {};
        f1_nand_registers.PCR2 = 0x18U;
        f1_fsmc_rcc = {};
        f1_fsmc_rcc.CR = RCC_CR_HSION | RCC_CR_HSIRDY;
        for (auto& gpio : f1_fsmc_gpios) {
            gpio = {};
            gpio.CRL = gpio.CRH = 0x44444444U;
        }
        f1_fsmc_gpios[0].IDR = ready_pin;
        write_count = read_count = id_index = 0U;
        command = 0U;
        device_id = 0x76U;
        now = 100U;
        automatic_clock = true;
        config.pins = pins;
        config.pin_count = std::size(pins);
        config.geometry = {512U, 16U, 32U, 4096U, 512U, 8U, 1U, 3U};
        config.ready_delay_us = 2U;
        config.tclr = config.tar = 1U;
        config.common = config.attribute = {1U, 3U, 1U, 1U};
    }

    void prepare() {
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_prepare(&state, &config));
        automatic_clock = false;
        write_count = read_count = 0U;
    }

    void issue(nx_nand_request_t& request, uint8_t opcode) {
        ASSERT_EQ(NX_SUCCESS, nx_nand_submit(&port, &request));
        for (unsigned step = 0U; step < 4U && write_count == 0U; ++step) {
            (void)nx_nand_service(&port);
        }
        ASSERT_EQ(5U, write_count);
        EXPECT_EQ((Write{command_address, opcode}), bus_writes[0]);
        EXPECT_EQ((Write{latch_address, 0U}), bus_writes[1]);
        EXPECT_EQ((Write{latch_address, static_cast<uint8_t>(request.page)}),
                  bus_writes[2]);
        EXPECT_EQ(
            (Write{latch_address, static_cast<uint8_t>(request.page >> 8U)}),
            bus_writes[3]);
        EXPECT_EQ(
            (Write{latch_address, static_cast<uint8_t>(request.page >> 16U)}),
            bus_writes[4]);
        EXPECT_EQ(0U, read_count);
    }

    void settle(nx_nand_request_t& request, nx_result_t expected,
                size_t expected_bytes) {
        nx_result_t result = NX_ERROR_STATE;
        size_t bytes = 0U;
        nx_result_t observed =
            nx_request_result(&request.base, &result, &bytes);
        for (unsigned step = 0U; step < 40U && observed == NX_ERROR_BUSY;
             ++step) {
            ++now;
            size_t before = read_count;
            (void)nx_nand_service(&port);
            EXPECT_LE(read_count - before, 32U);
            observed = nx_request_result(&request.base, &result, &bytes);
        }
        ASSERT_EQ(NX_SUCCESS, observed);
        EXPECT_EQ(expected, result);
        EXPECT_EQ(expected_bytes, bytes);
    }
};

TEST_F(F1Nand, DoesNotResetMediaWithAnEarlierOperationStillBusy) {
    f1_fsmc_gpios[0].IDR = 0U;
    const nx_time_us_t start = now;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_stm32f1_fsmc_nand_prepare(&state, &config));
    EXPECT_LT(now - start, 2100U);
    EXPECT_EQ(0U, write_count);
    EXPECT_EQ(0U, read_count);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
    EXPECT_EQ(0x18U, f1_nand_registers.PCR2);
    EXPECT_EQ(0U, f1_fsmc_rcc.AHBENR & RCC_AHBENR_FSMCEN);
}

TEST_F(F1Nand, AdmitsOnlyReviewedSignatureWithoutHardwareWait) {
    device_id = 0x79U;
    EXPECT_NE(NX_SUCCESS, nx_stm32f1_fsmc_nand_prepare(&state, &config));
    EXPECT_EQ(nullptr, nx_nand_geometry(&port));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));

    device_id = 0x76U;
    ASSERT_NO_FATAL_FAILURE(prepare());
    const nx_nand_geometry_t* geometry = nx_nand_geometry(&port);
    ASSERT_NE(nullptr, geometry);
    EXPECT_EQ(512U, geometry->page_bytes);
    EXPECT_EQ(16U, geometry->oob_bytes);
    EXPECT_EQ(4096U, geometry->blocks);
    EXPECT_EQ(0U, f1_nand_registers.PCR2 & FSMC_PCRx_PWAITEN);
    EXPECT_EQ(4U, (f1_fsmc_gpios[0].CRL >> 24U) & 0xfU);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
    EXPECT_EQ(0x18U, f1_nand_registers.PCR2);
}

TEST_F(F1Nand, ReadsOnlyTwoDefinedIdBytes) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    uint8_t id[3]{};
    EXPECT_NE(NX_SUCCESS, nx_nand_id(&port, id, sizeof(id)));
    EXPECT_EQ(0U, write_count);
    automatic_clock = true;
    EXPECT_EQ(NX_SUCCESS, nx_nand_id(&port, id, 2U));
    EXPECT_EQ(0x20U, id[0]);
    EXPECT_EQ(0x76U, id[1]);
    EXPECT_EQ(0U, id[2]);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
}

TEST_F(F1Nand, PageAndOobUseOneSmallPageReadAndBoundedProgress) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_nand_request_t request{};
    std::array<uint8_t, 512U> data{};
    std::array<uint8_t, 16U> oob{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_nand_prepare(&request, now + 1000U));
    request.operation = NX_NAND_READ_PAGE;
    request.page = 0x10020U;
    request.data = data.data();
    request.bytes = data.size();
    request.oob = oob.data();
    request.oob_bytes = oob.size();
    ASSERT_NO_FATAL_FAILURE(issue(request, 0x00U));
    f1_fsmc_gpios[0].IDR = 0U;
    now += 30U;
    (void)nx_nand_service(&port);
    EXPECT_EQ(0U, read_count);
    f1_fsmc_gpios[0].IDR = ready_pin;
    ASSERT_NO_FATAL_FAILURE(settle(request, NX_SUCCESS, 528U));
    EXPECT_EQ(5U, write_count);
    EXPECT_EQ(528U, read_count);
    EXPECT_EQ(0U, data.front());
    EXPECT_EQ(255U, data.back());
    EXPECT_EQ(0U, oob.front());
    EXPECT_EQ(15U, oob.back());
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
}

TEST_F(F1Nand, CancelsSpareReadOnlyAfterDeviceReturnsReady) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_nand_request_t request{};
    std::array<uint8_t, 16U> oob{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_nand_prepare(&request, now + 1000U));
    request.operation = NX_NAND_READ_OOB;
    request.page = 31U;
    request.oob = oob.data();
    request.oob_bytes = oob.size();
    ASSERT_NO_FATAL_FAILURE(issue(request, 0x50U));
    f1_fsmc_gpios[0].IDR = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_nand_cancel(&port, &request));
    now += 12U;
    (void)nx_nand_service(&port);
    nx_result_t result = NX_ERROR_STATE;
    size_t bytes = 0U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_request_result(&request.base, &result, &bytes));
    EXPECT_NE(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
    EXPECT_EQ(0U, read_count);
    f1_fsmc_gpios[0].IDR = ready_pin;
    ASSERT_NO_FATAL_FAILURE(settle(request, NX_ERROR_CANCELLED, 0U));
    EXPECT_EQ(0U, read_count);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
}

TEST_F(F1Nand, ReadsSixteenSpareBytesWithoutMainAreaOrConfirm) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_nand_request_t request{};
    std::array<uint8_t, 16U> oob{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_nand_prepare(&request, now + 1000U));
    request.operation = NX_NAND_READ_OOB;
    request.page = 131071U;
    request.oob = oob.data();
    request.oob_bytes = oob.size();
    ASSERT_NO_FATAL_FAILURE(issue(request, 0x50U));
    ASSERT_NO_FATAL_FAILURE(settle(request, NX_SUCCESS, oob.size()));
    EXPECT_EQ(5U, write_count);
    EXPECT_EQ(oob.size(), read_count);
    EXPECT_EQ(15U, oob.back());
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
}

TEST_F(F1Nand, TimeoutRetainsSpareStorageUntilTheDeviceIsReady) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_nand_request_t request{};
    std::array<uint8_t, 16U> oob{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_nand_prepare(&request, now + 16U));
    request.operation = NX_NAND_READ_OOB;
    request.oob = oob.data();
    request.oob_bytes = oob.size();
    ASSERT_NO_FATAL_FAILURE(issue(request, 0x50U));
    f1_fsmc_gpios[0].IDR = 0U;
    now += 20U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_nand_service(&port));
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_fsmc_nand_close(&state));
    EXPECT_EQ(0U, read_count);
    f1_fsmc_gpios[0].IDR = ready_pin;
    ASSERT_NO_FATAL_FAILURE(settle(request, NX_ERROR_TIMEOUT, 0U));
    EXPECT_EQ(0U, read_count);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
}

TEST_F(F1Nand, RefusesProgramEraseAndEccBeforeBusAccess) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_nand_ecc_format_t format{};
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_nand_ecc_format(&port, &format));
    nx_nand_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_nand_prepare(&request, now + 1000U));
    request.operation = NX_NAND_ERASE_BLOCK;
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_nand_submit(&port, &request));

    std::array<uint8_t, 512U> data{};
    request.operation = NX_NAND_PROGRAM_PAGE;
    request.data = data.data();
    request.bytes = data.size();
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_nand_submit(&port, &request));
    uint32_t ecc;
    request.operation = NX_NAND_READ_PAGE;
    request.ecc = &ecc;
    request.ecc_count = 1U;
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_nand_submit(&port, &request));
    EXPECT_EQ(0U, write_count);
    EXPECT_EQ(0U, read_count);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_fsmc_nand_close(&state));
}
