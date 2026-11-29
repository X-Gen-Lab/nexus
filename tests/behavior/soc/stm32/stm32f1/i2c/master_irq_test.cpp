/**
 * \file            master_irq_test.cpp
 * \brief           F103 controlled I2C master START retirement
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/i2c/master_irq.h"
#include "system/platform.h"
#include <gtest/gtest.h>

namespace {
constexpr unsigned cr1 = 0U;
constexpr unsigned cr2 = 1U;
constexpr unsigned data = 4U;
constexpr unsigned sr1 = 5U;
constexpr unsigned sr2 = 6U;
constexpr unsigned ccr = 7U;
constexpr uint32_t start_bit = 1U << 8U;
constexpr uint32_t stop_bit = 1U << 9U;
constexpr uint32_t ack_bit = 1U << 10U;
constexpr uint32_t pos_bit = 1U << 11U;
constexpr uint32_t swrst_bit = 1U << 15U;
constexpr uint32_t sb = 1U;
constexpr uint32_t addr = 1U << 1U;
constexpr uint32_t btf = 1U << 2U;
constexpr uint32_t add10 = 1U << 3U;
constexpr uint32_t rxne = 1U << 6U;
constexpr uint32_t txe = 1U << 7U;
constexpr uint32_t berr = 1U << 8U;
constexpr uint32_t arlo = 1U << 9U;
constexpr uint32_t af = 1U << 10U;
constexpr uint32_t master_busy = 3U;
constexpr uint32_t wires = GPIO_IDR_IDR6 | GPIO_IDR_IDR7;
nx_time_us_t now;
bool retirement_blocked;
bool refuse_source_withdrawal;
bool late_pending_error;
bool scl_hold_blocked;
bool scl_release_blocked;
unsigned retirements;
struct Window {
    uint32_t control;
    bool held;
};
Window addresses[2];
Window reads[4];
unsigned address_count;
unsigned read_count;

bool scl_is_held() {
    return ((f103_i2c_gpio.CRL >> 24U) & 15U) == 6U &&
           (f103_i2c_gpio.ODR & GPIO_IDR_IDR6) == 0U;
}
struct Vector {
    uint32_t enabled, pending, active, priority;
};
Vector event;
Vector error;
Vector& vector(IRQn_Type irq) {
    EXPECT_TRUE(irq == I2C1_EV_IRQn || irq == I2C1_ER_IRQn);
    return irq == I2C1_EV_IRQn ? event : error;
}

class F103MasterIrq : public testing::Test {
  protected:
    volatile uint32_t* registers = &f103_i2c.CR1;
    nx_stm32f1_i2c_irq_cold_t cold{};
    nx_i2c_v1_state_t state{};
    nx_i2c_v1_endpoint_t target{&state, 0x52U, 7U};
    const nx_i2c_port_t bus{&nx_i2c_v1_async_ops, &state};
    const nx_i2c_endpoint_t endpoint{&nx_i2c_v1_async_endpoint_ops, &target};
    nx_i2c_request_t request{};
    const uint8_t payload[2]{11U, 29U};
    uint8_t input[4]{0xccU, 0xccU, 0xccU, 0xccU};
    nx_i2c_message_t messages[2]{nx_i2c_message_write(payload, 1U),
                                 nx_i2c_message_write(payload + 1U, 1U)};

    void SetUp() override {
        now = 10U;
        retirements = 0U;
        retirement_blocked = false;
        refuse_source_withdrawal = false;
        late_pending_error = false;
        scl_hold_blocked = false;
        scl_release_blocked = false;
        address_count = 0U;
        read_count = 0U;
        f103_i2c = {};
        f103_i2c_afio = {};
        f103_i2c_rcc = {};
        f103_i2c_rcc.CR = RCC_CR_HSION | RCC_CR_HSIRDY;
        f103_i2c_gpio = {};
        f103_i2c_gpio.CRL = UINT32_C(0x44444444);
        f103_i2c_gpio.IDR = wires;
        event = {0U, 0U, 0U, 9U};
        error = {0U, 0U, 0U, 8U};
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_open(&state, &cold));
        nx_request_initialize(&request.base);
    }
    void submit(size_t count) {
        ASSERT_EQ(NX_SUCCESS,
                  nx_i2c_request_prepare(&request, messages, count, 100U));
        ASSERT_EQ(NX_SUCCESS, nx_i2c_endpoint_submit(&endpoint, &request));
        ASSERT_NE(0U, registers[cr1] & start_bit);
    }
    void irq(uint32_t flags, uint32_t bus_owner = master_busy) {
        registers[sr1] = flags;
        registers[sr2] = bus_owner;
        nx_i2c_v1_irq(&state);
    }
    void result(nx_result_t expected, size_t bytes) {
        nx_result_t code = NX_SUCCESS;
        size_t transferred = 99U;
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&request.base, &code, &transferred));
        EXPECT_EQ(expected, code);
        EXPECT_EQ(bytes, transferred);
    }
    void finish_write() {
        ASSERT_NO_FATAL_FAILURE(submit(1U));
        irq(sb);
        irq(addr);
        irq(txe);
        irq(btf);
        ASSERT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
        registers[cr1] &= ~stop_bit;
        irq(0U, 0U);
    }
};
} /* namespace */

extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}

extern "C" {
I2C_TypeDef f103_i2c{};
RCC_TypeDef f103_i2c_rcc{};
AFIO_TypeDef f103_i2c_afio{};
GPIO_TypeDef f103_i2c_gpio{};

bool nx_stm32f1_system_live(void) {
    return true;
}

uint32_t f103_i2c_read(const volatile uint32_t* field) {
    if (field == &f103_i2c_gpio.IDR && scl_is_held()) {
        return *field & ~static_cast<uint32_t>(GPIO_IDR_IDR6);
    }
    return *field;
}

void f103_i2c_write(volatile uint32_t* field, uint32_t value) {
    if (field == &f103_i2c_gpio.CRL) {
        const uint32_t scl_mode = (value >> 24U) & 15U;
        if ((scl_hold_blocked && scl_mode == 6U) ||
            (scl_release_blocked && scl_mode == 14U && scl_is_held())) {
            return;
        }
    }
    if (field == &f103_i2c.CR1 && value == I2C_CR1_SWRST) {
        ++retirements;
        if (retirement_blocked) {
            return;
        }
        f103_i2c.SR1 = 0U;
        f103_i2c.SR2 &= I2C_SR2_BUSY;
        f103_i2c.CR2 = 0U;
    }
    if (field == &f103_i2c_gpio.BSRR) {
        f103_i2c_gpio.ODR =
            (f103_i2c_gpio.ODR & ~(value >> 16U)) | (value & 0xFFFFU);
    }
    *field = value;
}

void nx_test_f103_i2c_address_cleared(void) {
    if (address_count < 2U) {
        addresses[address_count++] = {f103_i2c.CR1, scl_is_held()};
    }
}

uint8_t nx_test_f103_i2c_read_data(void) {
    EXPECT_LT(read_count, 4U);
    if (read_count < 4U) {
        reads[read_count++] = {f103_i2c.CR1, scl_is_held()};
    }
    return static_cast<uint8_t>(0x30U + read_count);
}

uint32_t nx_test_target_enabled(IRQn_Type irq) {
    return vector(irq).enabled;
}
uint32_t nx_test_target_pending(IRQn_Type irq) {
    return vector(irq).pending;
}
uint32_t nx_test_target_active(IRQn_Type irq) {
    return vector(irq).active;
}
uint32_t nx_test_target_priority(IRQn_Type irq) {
    return vector(irq).priority;
}
void nx_test_target_enable(IRQn_Type irq) {
    vector(irq).enabled = 1U;
}
void nx_test_target_disable(IRQn_Type irq) {
    vector(irq).enabled = 0U;
}
void nx_test_target_ack(IRQn_Type irq) {
    if (refuse_source_withdrawal) {
        f103_i2c.CR2 |= I2C_CR2_ITEVTEN;
    }
    vector(irq).pending = late_pending_error && irq == I2C1_ER_IRQn ? 1U : 0U;
}
void nx_test_target_set_priority(IRQn_Type irq, uint32_t priority) {
    vector(irq).priority = priority;
}
}

TEST_F(F103MasterIrq, PendingStartTimeoutReleasesLoanEvenWhilePeerHoldsBus) {
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    now = 100U;
    f103_i2c_gpio.IDR = 0U;
    registers[sr2] = 2U;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_TIMEOUT, 0U));
    EXPECT_EQ(1U, retirements);
    EXPECT_EQ(swrst_bit, registers[cr1]);
    EXPECT_EQ(2U, registers[sr2]);
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_port_recover(&bus));
    f103_i2c_gpio.IDR = wires;
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_port_recover(&bus));
    f103_i2c_gpio.IDR = GPIO_IDR_IDR7;
    irq(0U, 0U);
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_port_recover(&bus));
    f103_i2c_gpio.IDR = wires;
    EXPECT_EQ(NX_SUCCESS, nx_i2c_port_recover(&bus));
    EXPECT_EQ(50U, registers[ccr]);
}

TEST_F(F103MasterIrq, BusErrorWithStartPendingDoesNotAttemptStop) {
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(berr);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_EQ(0U, retirements);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 0U));
    EXPECT_EQ(1U, retirements);
}

TEST_F(F103MasterIrq, FailedResetRetainsLoanAndLateIrqCannotReadBuffer) {
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    retirement_blocked = true;
    now = 100U;
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    irq(sb | txe | btf);
    EXPECT_EQ(0U, registers[data]);
    EXPECT_EQ(NX_ERROR_BUSY, nx_i2c_port_stop(&bus));
    retirement_blocked = false;
    event.active = 1U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_i2c_port_stop(&bus));
    event.active = 0U;
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_close(&state, &cold));
    EXPECT_EQ(event.priority, 9U);
    EXPECT_EQ(error.priority, 8U);
    EXPECT_EQ(event.enabled | error.enabled, 0U);
    EXPECT_EQ(0U, f103_i2c_rcc.APB1ENR & RCC_APB1ENR_I2C1EN);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_TIMEOUT, 0U));
}

TEST_F(F103MasterIrq, ReceiveRejectedBeforeAccessToControllerOrDescriptor) {
    messages[0] = nx_i2c_message_read(input, sizeof(input));
    ASSERT_EQ(NX_SUCCESS, nx_i2c_request_prepare(&request, messages, 2U, 100U));
    EXPECT_EQ(NX_ERROR_UNSUPPORTED,
              nx_i2c_endpoint_submit(&endpoint, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(1U, registers[cr1]);
    EXPECT_EQ(8U, registers[cr2]);
    EXPECT_EQ(0xccU, input[0]);
}

TEST_F(F103MasterIrq, OneByteUsesElectricalAddressHoldAndDrainsStop) {
    messages[0] = nx_i2c_message_read(input, 1U);
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(sb);
    EXPECT_EQ(0xa5U, registers[data]);
    irq(addr);
    ASSERT_EQ(1U, address_count);
    EXPECT_TRUE(addresses[0].held);
    EXPECT_EQ(0U, addresses[0].control & ack_bit);
    EXPECT_FALSE(scl_is_held());
    EXPECT_NE(0U, registers[cr1] & stop_bit);
    irq(rxne);
    EXPECT_EQ(0x31U, input[0]);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    nx_i2c_port_service(&bus);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    registers[cr1] &= ~stop_bit;
    irq(0U, 0U);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, 1U));
}

TEST_F(F103MasterIrq, TwoBytesClearAckAfterAddressAndReleaseBeforeLastRead) {
    messages[0] = nx_i2c_message_read(input, 2U);
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(sb);
    irq(addr);
    ASSERT_EQ(1U, address_count);
    EXPECT_TRUE(addresses[0].held);
    EXPECT_EQ(ack_bit | pos_bit, addresses[0].control & (ack_bit | pos_bit));
    EXPECT_EQ(pos_bit, registers[cr1] & (ack_bit | pos_bit));
    irq(btf);
    ASSERT_EQ(1U, read_count);
    EXPECT_TRUE(reads[0].held);
    EXPECT_NE(0U, reads[0].control & stop_bit);
    EXPECT_FALSE(scl_is_held());
    irq(rxne);
    ASSERT_EQ(2U, read_count);
    EXPECT_FALSE(reads[1].held);
    EXPECT_EQ(0x31U, input[0]);
    EXPECT_EQ(0x32U, input[1]);
    registers[cr1] &= ~stop_bit;
    irq(0U, 0U);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, 2U));
}

TEST_F(F103MasterIrq, WriteThenReadKeepsRepeatedStartAndHoldsThreeByteTail) {
    messages[1] = nx_i2c_message_read(input, sizeof(input));
    ASSERT_NO_FATAL_FAILURE(submit(2U));
    irq(sb);
    irq(addr);
    irq(txe);
    irq(btf);
    EXPECT_NE(0U, registers[cr1] & start_bit);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    irq(sb);
    EXPECT_EQ(0xa5U, registers[data]);
    irq(addr);
    irq(rxne);
    EXPECT_EQ(0U, read_count);
    irq(btf);
    ASSERT_EQ(1U, read_count);
    EXPECT_FALSE(reads[0].held);
    irq(btf);
    ASSERT_EQ(3U, read_count);
    EXPECT_TRUE(reads[1].held);
    EXPECT_EQ(0U, reads[1].control & (ack_bit | stop_bit));
    EXPECT_TRUE(reads[2].held);
    EXPECT_NE(0U, reads[2].control & stop_bit);
    irq(rxne);
    ASSERT_EQ(4U, read_count);
    EXPECT_FALSE(reads[3].held);
    EXPECT_EQ(0x34U, input[3]);
    registers[cr1] &= ~stop_bit;
    irq(0U, 0U);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, 5U));
}

TEST_F(F103MasterIrq, FailedSclHoldDoesNotClearAddressOrConsumeData) {
    messages[0] = nx_i2c_message_read(input, 1U);
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(sb);
    scl_hold_blocked = true;
    irq(addr);
    EXPECT_EQ(0U, address_count);
    EXPECT_EQ(0U, read_count);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 0U));
    EXPECT_EQ(1U, retirements);
    EXPECT_FALSE(scl_is_held());
}

TEST_F(F103MasterIrq, FailedSclReleaseQuarantinesUntilReadback) {
    messages[0] = nx_i2c_message_read(input, 2U);
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(sb);
    scl_release_blocked = true;
    irq(addr);
    EXPECT_TRUE(scl_is_held());
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    irq(btf | rxne);
    EXPECT_EQ(0U, read_count);
    scl_release_blocked = false;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 0U));
    EXPECT_FALSE(scl_is_held());
}

TEST_F(F103MasterIrq, TenBitReadsSendWritePrefixBeforeRepeatedReadHeader) {
    target.address = 0x2a5U;
    target.address_bits = 10U;
    messages[0] = nx_i2c_message_read(input, 1U);
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(sb);
    EXPECT_EQ(0xf4U, registers[data]);
    irq(add10);
    EXPECT_EQ(0xa5U, registers[data]);
    irq(addr);
    EXPECT_NE(0U, registers[cr1] & start_bit);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    irq(sb);
    EXPECT_EQ(0xf5U, registers[data]);
    irq(addr);
    ASSERT_EQ(2U, address_count);
    EXPECT_FALSE(addresses[0].held);
    EXPECT_TRUE(addresses[1].held);
    irq(rxne);
    registers[cr1] &= ~stop_bit;
    irq(0U, 0U);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, 1U));
}

TEST_F(F103MasterIrq, TenBitReceiveRestartTimeoutRetiresWithoutStop) {
    target.address = 0x2a5U;
    target.address_bits = 10U;
    messages[0] = nx_i2c_message_read(input, 1U);
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(sb);
    irq(add10);
    irq(addr);
    /* A late bus transition has cleared START before the handler sees SB. */
    registers[cr1] &= ~start_bit;
    now = 100U;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_TIMEOUT, 0U));
    EXPECT_EQ(swrst_bit, registers[cr1]);
    EXPECT_EQ(1U, retirements);
}

TEST_F(F103MasterIrq, RepeatedStartCountsAcknowledgedPrefixAndDrainsStop) {
    ASSERT_NO_FATAL_FAILURE(submit(2U));
    irq(sb);
    EXPECT_EQ(0xa4U, registers[data]);
    irq(addr);
    irq(txe);
    EXPECT_EQ(11U, registers[data]);
    irq(btf);
    EXPECT_NE(0U, registers[cr1] & start_bit);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    irq(sb);
    irq(addr);
    irq(txe);
    EXPECT_EQ(29U, registers[data]);
    irq(btf);
    EXPECT_NE(0U, registers[cr1] & stop_bit);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    registers[cr1] &= ~stop_bit;
    irq(0U, 0U);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, 2U));
    EXPECT_EQ(0U, retirements);
}

TEST_F(F103MasterIrq, ArbitrationLossNeverInjectsStopIntoWire) {
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    registers[cr1] &= ~start_bit;
    irq(arlo, 2U);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_ARBITRATION, 0U));
    EXPECT_EQ(0U, retirements);
}

TEST_F(F103MasterIrq, NackPreservesAcknowledgedPrefixOfTwoMessages) {
    ASSERT_NO_FATAL_FAILURE(submit(2U));
    irq(sb);
    irq(addr);
    irq(txe);
    irq(btf);
    irq(sb);
    irq(af);
    EXPECT_NE(0U, registers[cr1] & stop_bit);
    registers[cr1] &= ~stop_bit;
    irq(0U, 0U);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_NACK, 1U));
    EXPECT_EQ(0U, retirements);
}

TEST_F(F103MasterIrq, StuckStopCannotPublishSuccessfulTransfer) {
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(sb);
    irq(addr);
    irq(txe);
    irq(btf);
    EXPECT_NE(0U, registers[cr1] & stop_bit);
    now = 1010U;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 1U));
    EXPECT_EQ(1U, retirements);
}

TEST_F(F103MasterIrq, WireIdleDoesNotRetireAnEnabledPeripheralSource) {
    refuse_source_withdrawal = true;
    ASSERT_NO_FATAL_FAILURE(finish_write());
    ASSERT_NE(0U, registers[cr2] & I2C_CR2_ITEVTEN);
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    now = 1010U;
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    refuse_source_withdrawal = false;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 1U));
    EXPECT_EQ(0U, registers[cr2]);
}

TEST_F(F103MasterIrq, LatePendingErrorAfterAcknowledgeRetainsTheRequest) {
    ASSERT_NO_FATAL_FAILURE(finish_write());
    late_pending_error = true;
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_EQ(1U, error.pending);
    late_pending_error = false;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, 1U));
    EXPECT_EQ(0U, error.pending);
}

TEST_F(F103MasterIrq, ActiveEventAfterWireIdleRetainsTheRequest) {
    ASSERT_NO_FATAL_FAILURE(finish_write());
    event.active = 1U;
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    event.active = 0U;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, 1U));
}
