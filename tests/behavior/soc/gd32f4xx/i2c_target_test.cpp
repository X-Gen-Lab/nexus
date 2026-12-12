/**
 * \file            i2c_target_test.cpp
 * \brief           Finite I2C0 target using the real GD32 SPL and C port
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/i2c/target.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_i2c.h"
#include "gd32f4xx_rcu.h"
#include "nexus/arch/arch.h"

#include <gtest/gtest.h>
#include <sys/mman.h>

#include <array>
#include <deque>
#include <vector>

namespace {
constexpr auto direction =
#ifdef NX_GD32_I2C_TARGET_TX
    NX_I2C_TARGET_TRANSMIT;
#else
    NX_I2C_TARGET_RECEIVE;
#endif
constexpr uint32_t clock_hz = 16000000U;
constexpr uint32_t speed_hz = 100000U;
constexpr uint32_t address = 0x52U;

struct Model {
    bool system_ready{true}, masked{}, in_irq{}, bad_reset{}, bad_enable{};
    bool ack_before_borrow{};
    uint64_t now{1};
    unsigned resets{};
    uintptr_t ram_begin{}, ram_end{}, flash_begin{}, flash_end{};
    std::array<bool, 2> enabled{}, pending{}, active{};
    std::array<uint32_t, 2> priority{2, 3};
    std::deque<uint8_t> incoming;
    std::vector<uint8_t> outgoing;
    nx_i2c_target_request_t* request{};
};
Model wire;

unsigned index(IRQn_Type vector) {
    return vector == I2C0_EV_IRQn ? 0U : 1U;
}

class Gd32I2cTarget : public testing::Test {
  protected:
    nx_gd32_i2c_target_t owner{};
    nx_i2c_target_port_t port{&nx_gd32_i2c_target_ops, &owner};
    nx_i2c_target_request_t request{};
    uint8_t receive[4]{0xcc, 0xcc, 0xcc, 0xcc};
    const uint8_t transmit[2]{0x13, 0xa9};
    void* peripheral{MAP_FAILED};

    void SetUp() override {
        peripheral = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                          PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        ASSERT_NE(peripheral, MAP_FAILED);
        wire = {};
        wire.request = &request;
        wire.ram_begin = reinterpret_cast<uintptr_t>(&owner);
        wire.ram_end = reinterpret_cast<uintptr_t>(receive + sizeof(receive));
        wire.flash_begin = reinterpret_cast<uintptr_t>(transmit);
        wire.flash_end = wire.flash_begin + sizeof(transmit);
        RCU_AHB1EN = RCU_AHB1EN_PBEN;
        GPIO_ISTAT(GPIOB) = GPIO_PIN_6 | GPIO_PIN_7;
        nx_request_initialize(&request.base);
    }
    void TearDown() override {
        if (peripheral != MAP_FAILED) {
            EXPECT_EQ(munmap(peripheral, 0x30000U), 0);
        }
    }
    void open() {
        ASSERT_EQ(
            nx_gd32_i2c_target_prepare(&owner, clock_hz, speed_hz, address),
            NX_SUCCESS);
        EXPECT_EQ(I2C_CTL0(I2C0), 0U);
        EXPECT_EQ(wire.priority, (std::array<uint32_t, 2>{0, 0}));
    }
    nx_result_t prepare(size_t bytes = 2U, uint64_t deadline = 100U) {
        return direction == NX_I2C_TARGET_RECEIVE
                   ? nx_i2c_target_prepare(&port, &request, receive, bytes,
                                           nullptr, 0U, direction, deadline)
                   : nx_i2c_target_prepare(&port, &request, nullptr, 0U,
                                           transmit, bytes, direction,
                                           deadline);
    }
    void submit(size_t bytes = 2U) {
        ASSERT_EQ(prepare(bytes), NX_SUCCESS);
        ASSERT_EQ(nx_i2c_target_submit(&port, &request), NX_SUCCESS);
        EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
        EXPECT_EQ(I2C_SADDR0(I2C0), address << 1U);
        EXPECT_NE(I2C_CTL0(I2C0) & I2C_CTL0_ACKEN, 0U);
        EXPECT_FALSE(wire.ack_before_borrow);
    }
    void irq(uint32_t status) {
        I2C_STAT0(I2C0) = status;
        wire.in_irq = true;
        nx_gd32_i2c_target_irq(&owner);
        wire.in_irq = false;
    }
    void match(bool sending = direction == NX_I2C_TARGET_TRANSMIT) {
        I2C_STAT1(I2C0) = I2C_STAT1_I2CBSY | (sending ? I2C_STAT1_TR : 0U);
        irq(I2C_STAT0_ADDSEND);
    }
    void settle(nx_result_t expected, size_t bytes) {
        nx_i2c_target_service(&port);
        nx_result_t result = NX_ERROR_BUSY;
        size_t transferred = 0U;
        ASSERT_EQ(nx_request_result(&request.base, &result, &transferred),
                  NX_SUCCESS);
        EXPECT_EQ(result, expected);
        EXPECT_EQ(transferred, bytes);
        EXPECT_EQ(I2C_CTL0(I2C0), 0U);
        EXPECT_EQ(I2C_CTL1(I2C0), 0U);
        EXPECT_EQ(wire.enabled, (std::array<bool, 2>{false, false}));
    }
};
} /* namespace */

extern "C" uintptr_t nx_gd32_model_target_ram_begin(void) {
    return wire.ram_begin;
}
extern "C" uintptr_t nx_gd32_model_target_ram_end(void) {
    return wire.ram_end;
}
extern "C" uintptr_t nx_gd32_model_target_flash_begin(void) {
    return wire.flash_begin;
}
extern "C" uintptr_t nx_gd32_model_target_flash_end(void) {
    return wire.flash_end;
}
extern "C" bool nx_gd32_system_ready(void) {
    return wire.system_ready;
}
extern "C" bool nx_arch_in_isr(void) {
    return wire.in_irq;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return wire.masked;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    const bool saved = wire.masked;
    wire.masked = true;
    return {saved ? 1U : 0U};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t saved) {
    wire.masked = saved.value != 0U;
}
extern "C" void nx_arch_dsb(void) {
}
extern "C" void nx_arch_isb(void) {
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return wire.now;
}
extern "C" uint32_t nx_gd32_system_irq_enabled(IRQn_Type vector) {
    return wire.enabled[index(vector)];
}
extern "C" uint32_t nx_gd32_system_irq_pending(IRQn_Type vector) {
    return wire.pending[index(vector)];
}
extern "C" uint32_t nx_gd32_system_irq_active(IRQn_Type vector) {
    return wire.active[index(vector)];
}
extern "C" uint32_t nx_gd32_system_irq_get_priority(IRQn_Type vector) {
    return wire.priority[index(vector)];
}
extern "C" void nx_gd32_system_irq_priority(IRQn_Type vector, uint32_t value) {
    wire.priority[index(vector)] = value;
}
extern "C" void nx_gd32_system_irq_enable(IRQn_Type vector) {
    if (!wire.bad_enable)
        wire.enabled[index(vector)] = true;
}
extern "C" void nx_gd32_system_irq_disable(IRQn_Type vector) {
    wire.enabled[index(vector)] = false;
}
extern "C" void nx_gd32_system_irq_clear(IRQn_Type vector) {
    wire.pending[index(vector)] = false;
}

extern "C" void __real_i2c_ack_config(uint32_t, uint32_t);
extern "C" void __wrap_i2c_ack_config(uint32_t controller, uint32_t ack) {
    if (ack == I2C_ACK_ENABLE)
        wire.ack_before_borrow =
            !wire.masked || !wire.request ||
            nx_request_state(&wire.request->base) != NX_REQUEST_ACTIVE ||
            !wire.enabled[0] || !wire.enabled[1];
    __real_i2c_ack_config(controller, ack);
}
extern "C" void __real_i2c_deinit(uint32_t);
extern "C" void __wrap_i2c_deinit(uint32_t controller) {
    ++wire.resets;
    if (!wire.bad_reset) {
        __real_i2c_deinit(controller);
        for (unsigned offset = 0U; offset <= 0x24U; offset += 4U)
            REG32(controller + offset) = 0U;
    }
}
extern "C" void __real_i2c_data_transmit(uint32_t, uint8_t);
extern "C" void __wrap_i2c_data_transmit(uint32_t controller, uint8_t byte) {
    __real_i2c_data_transmit(controller, byte);
    wire.outgoing.push_back(byte);
    I2C_STAT0(I2C0) &= ~(I2C_STAT0_BTC | I2C_STAT0_TBE);
}
extern "C" uint8_t __real_i2c_data_receive(uint32_t);
extern "C" uint8_t __wrap_i2c_data_receive(uint32_t controller) {
    if (wire.incoming.empty()) {
        ADD_FAILURE() << "Read without an observed payload";
        return 0U;
    }
    I2C_DATA(controller) = wire.incoming.front();
    wire.incoming.pop_front();
    I2C_STAT0(controller) &= ~I2C_STAT0_BTC;
    if (wire.incoming.empty())
        I2C_STAT0(controller) &= ~I2C_STAT0_RBNE;
    return __real_i2c_data_receive(controller);
}

TEST_F(Gd32I2cTarget, ColdOwnerRejectsForeignGateVectorAndInvalidAddress) {
    wire.pending[1] = true;
    EXPECT_EQ(nx_gd32_i2c_target_admit(&owner, clock_hz, speed_hz, address),
              NX_ERROR_BUSY);
    wire.pending[1] = false;
    RCU_APB1EN = RCU_APB1EN_I2C0EN;
    EXPECT_EQ(nx_gd32_i2c_target_admit(&owner, clock_hz, speed_hz, address),
              NX_ERROR_BUSY);
    RCU_APB1EN = 0U;
    EXPECT_EQ(nx_gd32_i2c_target_admit(&owner, clock_hz, speed_hz, 0U),
              NX_ERROR_INVALID);
    EXPECT_EQ(wire.resets, 0U);
    EXPECT_EQ(wire.priority, (std::array<uint32_t, 2>{2, 3}));
}

TEST_F(Gd32I2cTarget, CloseRestoresPadsAndPriorVectorPriorities) {
    GPIO_CTL(GPIOB) = 0x10008000U;
    GPIO_OMODE(GPIOB) = GPIO_PIN_7;
    GPIO_AFSEL0(GPIOB) = 0x81000000U;
    open();
    EXPECT_EQ(nx_gd32_i2c_target_close(&owner), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOB), 0x10008000U);
    EXPECT_EQ(GPIO_OMODE(GPIOB), GPIO_PIN_7);
    EXPECT_EQ(GPIO_AFSEL0(GPIOB), 0x81000000U);
    EXPECT_EQ(wire.priority, (std::array<uint32_t, 2>{2, 3}));
    EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_I2C0EN, 0U);
}

TEST_F(Gd32I2cTarget, AdmissionRechecksIdleBeforeBorrowOrAck) {
    open();
    ASSERT_EQ(prepare(), NX_SUCCESS);
    wire.pending[0] = true;
    EXPECT_EQ(nx_i2c_target_submit(&port, &request), NX_ERROR_BUSY);
    wire.pending[0] = false;
    GPIO_ISTAT(GPIOB) = GPIO_PIN_6;
    EXPECT_EQ(nx_i2c_target_submit(&port, &request), NX_ERROR_BUSY);
    GPIO_ISTAT(GPIOB) = GPIO_PIN_6 | GPIO_PIN_7;
    I2C_SADDR1(I2C0) = 1U;
    EXPECT_EQ(nx_i2c_target_submit(&port, &request), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(I2C_SADDR1(I2C0), 1U);
    EXPECT_EQ(I2C_CTL0(I2C0), 0U);
    EXPECT_TRUE(wire.outgoing.empty());
}

TEST_F(Gd32I2cTarget, InvalidOrStaleRequestPreservesColdHardware) {
    open();
    EXPECT_EQ(prepare(0U), NX_ERROR_INVALID);
    EXPECT_EQ(prepare(2U, NX_DEADLINE_NEVER), NX_ERROR_INVALID);
    EXPECT_EQ(prepare(2U, wire.now), NX_ERROR_TIMEOUT);
    ASSERT_EQ(prepare(), NX_SUCCESS);
    ASSERT_EQ(nx_i2c_target_recover(&port), NX_SUCCESS);
    EXPECT_EQ(nx_i2c_target_submit(&port, &request), NX_ERROR_STATE);
    EXPECT_EQ(I2C_CTL0(I2C0), 0U);
}

TEST_F(Gd32I2cTarget, UnlinkedExternalMemoryIsRejectedWithoutAck) {
    open();
    uint8_t* const exmc = reinterpret_cast<uint8_t*>(0xa0000000U);
    const nx_result_t result =
        direction == NX_I2C_TARGET_RECEIVE
            ? nx_i2c_target_prepare(&port, &request, exmc, 2U, nullptr, 0U,
                                    direction, 100U)
            : nx_i2c_target_prepare(&port, &request, nullptr, 0U, exmc, 2U,
                                    direction, 100U);
    EXPECT_EQ(result, NX_ERROR_INVALID);
    EXPECT_EQ(I2C_CTL0(I2C0), 0U);
    EXPECT_EQ(I2C_CTL1(I2C0), 0U);
}

TEST_F(Gd32I2cTarget, DescriptorAndReceiveCannotWriteLinkedFlash) {
    open();
    auto* const flash_descriptor =
        reinterpret_cast<nx_i2c_target_request_t*>(wire.flash_begin);
    EXPECT_EQ(nx_i2c_target_submit(&port, flash_descriptor), NX_ERROR_INVALID);
    if (direction == NX_I2C_TARGET_RECEIVE) {
        auto* const flash = reinterpret_cast<uint8_t*>(wire.flash_begin);
        EXPECT_EQ(nx_i2c_target_prepare(&port, &request, flash, 1U, nullptr, 0U,
                                        direction, 100U),
                  NX_ERROR_INVALID);
    }
    EXPECT_EQ(I2C_CTL0(I2C0), 0U);
}

TEST_F(Gd32I2cTarget, WrongDirectionAndRepeatedStartsTerminateWithoutPayload) {
    open();
    submit();
    match(direction != NX_I2C_TARGET_TRANSMIT);
    settle(NX_ERROR_IO, 0U);
    EXPECT_EQ(request.faults, NX_I2C_TARGET_PROTOCOL_ERROR);
    EXPECT_EQ(request.address_phases, 0U);
    EXPECT_TRUE(wire.outgoing.empty());

    submit();
    match();
    match();
    settle(NX_ERROR_IO, 0U);
    EXPECT_EQ(request.faults, NX_I2C_TARGET_PROTOCOL_ERROR);
    EXPECT_EQ(request.address_phases, 1U);
}

TEST_F(Gd32I2cTarget, PartialVectorArmFailureRemainsBorrowedUntilService) {
    open();
    ASSERT_EQ(prepare(), NX_SUCCESS);
    wire.bad_enable = true;
    ASSERT_EQ(nx_i2c_target_submit(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(I2C_CTL0(I2C0) & I2C_CTL0_ACKEN, 0U);
    settle(NX_ERROR_IO, 0U);
}

TEST_F(Gd32I2cTarget, UnverifiedResetAndActiveVectorRetainBorrow) {
    open();
    submit();
    match();
    ASSERT_EQ(nx_i2c_target_cancel(&port, &request), NX_SUCCESS);
    wire.bad_reset = true;
    nx_i2c_target_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_i2c_target_recover(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd32_i2c_target_close(&owner), NX_ERROR_BUSY);
    wire.bad_reset = false;
    wire.active[0] = true;
    nx_i2c_target_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    wire.active[0] = false;
    settle(NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(nx_i2c_target_recover(&port), NX_ERROR_STATE);
    EXPECT_EQ(nx_gd32_i2c_target_close(&owner), NX_SUCCESS);
}

TEST_F(Gd32I2cTarget, DeadlineAndClockLossCannotPublishSuccess) {
    open();
    submit();
    wire.now = 100U;
    match();
    settle(NX_ERROR_TIMEOUT, 0U);
    wire.now = 1U;

    submit();
    wire.system_ready = false;
    match();
    settle(NX_ERROR_IO, 0U);
    EXPECT_TRUE(wire.outgoing.empty());
}

TEST_F(Gd32I2cTarget, RealErrorsWinOverCoincidentWireEvents) {
    open();
    submit();
    match();
    irq(I2C_STAT0_BERR | I2C_STAT0_OUERR | I2C_STAT0_STPDET);
    settle(NX_ERROR_IO, 0U);
    EXPECT_EQ(request.faults, NX_I2C_TARGET_BUS_ERROR | NX_I2C_TARGET_OVERRUN);
    EXPECT_EQ(request.matched_address, address);
}

#if defined(NX_GD32_I2C_TARGET_TX)
TEST_F(Gd32I2cTarget, SingleBytePipelineCountsOnlyBtcOrTerminalNack) {
    open();
    submit();
    match();
    ASSERT_EQ(wire.outgoing, (std::vector<uint8_t>{0x13}));
    irq(I2C_STAT0_TBE);
    EXPECT_EQ(wire.outgoing.size(), 1U);
    irq(I2C_STAT0_TBE | I2C_STAT0_BTC);
    ASSERT_EQ(wire.outgoing, (std::vector<uint8_t>{0x13, 0xa9}));
    irq(I2C_STAT0_AERR | I2C_STAT0_STPDET);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    settle(NX_SUCCESS, 2U);
    EXPECT_EQ(request.tx_completed, 2U);
    EXPECT_EQ(request.faults, 0U);
}

TEST_F(Gd32I2cTarget, ShortReadAndContinuationReportProvenPrefix) {
    open();
    submit();
    match();
    irq(I2C_STAT0_AERR);
    settle(NX_ERROR_IO, 1U);
    EXPECT_EQ(wire.outgoing, (std::vector<uint8_t>{0x13}));
    EXPECT_EQ(request.faults, NX_I2C_TARGET_PROTOCOL_ERROR);

    wire.outgoing.clear();
    submit(1U);
    match();
    irq(I2C_STAT0_BTC | I2C_STAT0_TBE);
    settle(NX_ERROR_IO, 1U);
    EXPECT_EQ(wire.outgoing, (std::vector<uint8_t>{0x13}));
}
#else
TEST_F(Gd32I2cTarget, CoalescedStopAndTwoBufferedBytesAreConsumedBeforeDrain) {
    open();
    submit();
    match();
    wire.incoming = {0x12, 0xa6};
    irq(I2C_STAT0_BTC | I2C_STAT0_RBNE | I2C_STAT0_STPDET);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    settle(NX_SUCCESS, 2U);
    EXPECT_EQ(request.rx_received, 2U);
    EXPECT_EQ(receive[0], 0x12);
    EXPECT_EQ(receive[1], 0xa6);
    EXPECT_EQ(receive[2], 0xcc);
}

TEST_F(Gd32I2cTarget,
       RxOverflowRetainsOnlyValidPrefixAndDeadlineRemainsAbsolute) {
    open();
    submit(1U);
    match();
    wire.incoming = {0x12, 0x55};
    irq(I2C_STAT0_BTC | I2C_STAT0_RBNE);
    settle(NX_ERROR_OVERFLOW, 1U);
    EXPECT_EQ(request.faults, NX_I2C_TARGET_OVERRUN);
    EXPECT_EQ(receive[0], 0x12);
    EXPECT_EQ(receive[1], 0xcc);
    EXPECT_EQ(wire.incoming.size(), 1U);

    submit();
    match();
    irq(I2C_STAT0_STPDET);
    wire.now = 100U;
    settle(NX_ERROR_TIMEOUT, 0U);
}
#endif
