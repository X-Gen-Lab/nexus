/**
 * \file            i2c_test.cpp
 * \brief           Exercise live F103 polling I2C with a register bus
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "../../../at24c02_polling.h"
#include "drivers/i2c/instance.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include "stm32f1xx.h"
#include <array>
#include <gtest/gtest.h>

I2C_TypeDef f103_i2c{};
RCC_TypeDef f103_i2c_rcc{};
AFIO_TypeDef f103_i2c_afio{};
GPIO_TypeDef f103_i2c_gpio{};

static constexpr uint32_t scl = 1U << 6U;
static constexpr uint32_t sda = 1U << 7U;
static constexpr uint32_t lines = scl | sda;
static constexpr uint32_t pad_fields = UINT32_C(0xff000000);
static constexpr uint32_t gpio_open_drain = UINT32_C(0x66000000);
static constexpr uint32_t i2c_open_drain = UINT32_C(0xee000000);
static constexpr std::array<uint32_t, 4> recovery_edges = {scl, 0U, scl, lines};
static constexpr uint8_t address = 0x49U;
static constexpr uint16_t long_address = 0x2abU;
static constexpr uint8_t long_write = 0xf4U;
static constexpr uint8_t long_read = 0xf5U;

static struct {
    nx_time_us_t now;
    uint32_t writes;
    uint32_t starts;
    uint32_t stops;
    uint32_t resets;
    uint32_t holds;
    uint32_t reads;
    uint32_t address_reads;
    uint32_t address_writes;
    uint32_t bytes_sent;
    uint32_t nack_tx_index;
    uint32_t late_error;
    uint32_t controls_after_loss;
    uint32_t lost_start_index;
    uint32_t nack_address_index;
    uint32_t address_error;
    uint32_t stop_error;
    bool lose_master_on_nack;
    uint8_t peer;
    uint32_t arbitration_address_index;
    uint32_t add10_reads;
    size_t address_count;
    std::array<uint8_t, 16> address_bytes;
    bool ten_bit;
    bool ten_selected;
    size_t read_length;
    bool arbitration;
    bool lose_start;
    bool hold_stop;
    bool lose_master_after_tx;
    bool false_busy;
    bool read_direction;
    bool observe_recovery;
    bool block_scl_release;
    bool block_i2c_mux;
    uint32_t externally_low;
    size_t recovery_pulls;
    size_t edge_count;
    size_t sample_count;
    std::array<uint32_t, recovery_edges.size()> gpio_edges;
    std::array<uint32_t, recovery_edges.size() + 1U> gpio_samples;
    const nx_i2c_port_t* reentrant_recovery;
    nx_result_t reentrant_result;
} bus;

/** \brief Model pull-ups and the two independently latched analog inputs. */
static void observe_open_drain() {
    if (!bus.observe_recovery)
        return;
    uint32_t previous = GPIOB->IDR & lines;
    const bool outputs = (GPIOB->CRL & pad_fields) == gpio_open_drain;
    if (outputs) {
        if (bus.block_scl_release && previous == 0U &&
            (GPIOB->ODR & lines) == scl)
            bus.externally_low = scl;
        GPIOB->IDR = GPIOB->ODR & lines & ~bus.externally_low;
    } else {
        GPIOB->IDR = lines & ~bus.externally_low;
    }
    const uint32_t levels = GPIOB->IDR & lines;
    if (outputs && levels != previous) {
        EXPECT_EQ(0U, I2C1->CR1 & I2C_CR1_PE);
        ASSERT_LT(bus.edge_count, bus.gpio_edges.size());
        bus.gpio_edges[bus.edge_count++] = levels;
        if (bus.edge_count == recovery_edges.size() &&
            bus.gpio_edges == recovery_edges)
            bus.false_busy = false;
    }
}

extern "C" uint32_t f103_i2c_read(const volatile uint32_t* field) {
    if (bus.observe_recovery && field == &GPIOB->IDR &&
        (GPIOB->CRL & pad_fields) == gpio_open_drain) {
        const uint32_t levels = GPIOB->IDR & lines;
        if (bus.sample_count == 0U ||
            bus.gpio_samples[bus.sample_count - 1U] != levels) {
            if (bus.sample_count < bus.gpio_samples.size())
                bus.gpio_samples[bus.sample_count++] = levels;
            else
                ADD_FAILURE() << "sampled unexpected recovery line transition";
        }
    }
    if (field == &I2C1->SR1 && (I2C1->SR1 & I2C_SR1_ADD10) != 0U) {
        ++bus.add10_reads;
    } else if (field == &I2C1->SR2 && (I2C1->SR1 & I2C_SR1_ADDR) != 0U) {
        EXPECT_GT(bus.address_reads, 0U);
        if (bus.read_direction) {
            const bool held = (GPIOB->IDR & scl) == 0U;
            const uint32_t flags = I2C1->CR1 & (I2C_CR1_ACK | I2C_CR1_POS);
            EXPECT_EQ(bus.read_length == 1U   ? 0U
                      : bus.read_length == 2U ? I2C_CR1_ACK | I2C_CR1_POS
                                              : I2C_CR1_ACK,
                      flags);
            EXPECT_EQ(bus.read_length <= 2U, held);
        }
        I2C1->SR1 &= ~(uint32_t)I2C_SR1_ADDR;
        I2C1->SR1 |=
            bus.read_direction ? (I2C_SR1_BTF | I2C_SR1_RXNE) : I2C_SR1_TXE;
    } else if (field == &I2C1->SR1 && (I2C1->SR1 & I2C_SR1_ADDR) != 0U) {
        ++bus.address_reads;
    } else if (field == &I2C1->DR) {
        if (bus.reads + 1U == bus.read_length) {
            I2C1->SR1 |= bus.late_error;
            if ((bus.late_error & I2C_SR1_ARLO) != 0U) {
                I2C1->SR2 &= ~(uint32_t)I2C_SR2_MSL;
            }
        }
        return 0x30U + bus.reads++;
    }
    return *field;
}

extern "C" void f103_i2c_write(volatile uint32_t* field, uint32_t value) {
    ++bus.writes;
    if (field == &I2C1->CR1) {
        if ((bus.late_error & I2C_SR1_ARLO) != 0U &&
            bus.reads == bus.read_length && bus.read_length != 0U) {
            ++bus.controls_after_loss;
        }
        if ((value & (I2C_CR1_START | I2C_CR1_STOP)) != 0U &&
            bus.read_direction && (I2C1->SR1 & I2C_SR1_SB) == 0U) {
            EXPECT_EQ(0U, value & I2C_CR1_ACK);
            EXPECT_EQ(0U, GPIOB->IDR & scl);
        }
        if ((value & I2C_CR1_SWRST) != 0U) {
            ++bus.resets;
            I2C1->CR2 = 0U;
            I2C1->SR1 = 0U;
            I2C1->SR2 = bus.false_busy ? I2C_SR2_BUSY : 0U;
            if (bus.observe_recovery) {
                EXPECT_EQ(i2c_open_drain, GPIOB->CRL & pad_fields);
                EXPECT_EQ(0U, I2C1->CR1 & I2C_CR1_PE);
            }
        }
        if ((value & I2C_CR1_START) != 0U) {
            if (bus.reentrant_recovery != nullptr) {
                const auto writes = bus.writes;
                bus.reentrant_result =
                    nx_i2c_port_recover(bus.reentrant_recovery);
                EXPECT_EQ(writes, bus.writes);
                bus.reentrant_recovery = nullptr;
            }
            ++bus.starts;
            if (!bus.lose_start && bus.starts != bus.lost_start_index) {
                I2C1->SR1 = I2C_SR1_SB | I2C_SR1_RXNE;
                I2C1->SR2 = I2C_SR2_BUSY | I2C_SR2_MSL;
                value &= ~(uint32_t)I2C_CR1_START;
            }
        }
        if ((value & I2C_CR1_STOP) != 0U) {
            ++bus.stops;
            I2C1->SR1 |= bus.stop_error;
            if (!bus.hold_stop) {
                I2C1->SR2 = 0U;
                value &= ~(uint32_t)I2C_CR1_STOP;
            }
            bus.read_direction = false;
            bus.ten_selected = false;
        }
    } else if (field == &I2C1->DR) {
        const bool start = (I2C1->SR1 & I2C_SR1_SB) != 0U;
        const bool low_address = (I2C1->SR1 & I2C_SR1_ADD10) != 0U;
        if (bus.ten_bit && (start || low_address)) {
            ASSERT_LT(bus.address_count, bus.address_bytes.size());
            bus.address_bytes[bus.address_count++] =
                static_cast<uint8_t>(value);
            if (bus.address_count == bus.nack_address_index) {
                I2C1->SR1 = I2C_SR1_AF;
            } else if (bus.address_count == bus.arbitration_address_index) {
                I2C1->SR1 = I2C_SR1_ARLO;
                I2C1->SR2 = 0U;
            } else if (low_address) {
                EXPECT_GT(bus.add10_reads, 0U);
                EXPECT_EQ(long_address & 0xffU, value);
                bus.ten_selected = true;
                ++bus.address_writes;
                I2C1->SR1 = I2C_SR1_ADDR;
            } else if (value == long_read) {
                EXPECT_TRUE(bus.ten_selected);
                bus.read_direction = true;
                ++bus.address_reads;
                I2C1->SR1 = I2C_SR1_ADDR;
            } else {
                EXPECT_EQ(long_write, value);
                bus.read_direction = false;
                bus.add10_reads = 0U;
                I2C1->SR1 = I2C_SR1_ADD10;
            }
        } else if (start) {
            EXPECT_EQ(bus.peer, value >> 1U);
            if (++bus.address_count == bus.nack_address_index) {
                I2C1->SR1 = I2C_SR1_AF | bus.address_error;
                if (bus.lose_master_on_nack ||
                    (bus.address_error & I2C_SR1_ARLO))
                    I2C1->SR2 = 0U;
                *field = value;
                return;
            }
            bus.read_direction = (value & 1U) != 0U;
            if (bus.read_direction) {
                ++bus.address_reads;
            } else {
                ++bus.address_writes;
            }
            I2C1->SR1 = I2C_SR1_ADDR;
            if (bus.arbitration) {
                I2C1->SR1 = I2C_SR1_ARLO;
                I2C1->SR2 = 0U;
            }
        } else {
            ++bus.bytes_sent;
            if (bus.lose_master_after_tx)
                I2C1->SR2 = I2C_SR2_BUSY;
            I2C1->SR1 = bus.bytes_sent == bus.nack_tx_index
                            ? I2C_SR1_AF
                            : (I2C_SR1_BTF | I2C_SR1_TXE);
        }
    } else if (field == &GPIOB->BSRR) {
        if (bus.observe_recovery && ((value >> 16U) & lines) != 0U)
            ++bus.recovery_pulls;
        GPIOB->ODR = (GPIOB->ODR | (value & UINT16_MAX)) & ~(value >> 16U);
        observe_open_drain();
    } else if (field == &GPIOB->CRL) {
        if (bus.observe_recovery) {
            if (bus.block_i2c_mux && (value & pad_fields) == i2c_open_drain)
                return;
            if ((value & pad_fields) == gpio_open_drain &&
                (GPIOB->CRL & pad_fields) != gpio_open_drain) {
                EXPECT_EQ(0U, I2C1->CR1 & I2C_CR1_PE);
                EXPECT_EQ(lines, GPIOB->ODR & lines);
            }
            GPIOB->CRL = value;
            observe_open_drain();
        } else if (((value >> 24U) & 0xFU) == 6U && (GPIOB->ODR & scl) == 0U) {
            ++bus.holds;
            GPIOB->IDR &= ~scl;
        } else {
            GPIOB->IDR |= scl;
        }
    } else if (field == &I2C1->SR1) {
        I2C1->SR1 &= value;
        return;
    }
    *field = value;
}

extern "C" nx_time_us_t nx_time_now_us(void) {
    return ++bus.now;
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

class F103I2C : public testing::Test {
  protected:
    nx_stm32f1_i2c_t state{};
    nx_stm32f1_i2c_endpoint_t addressed{&state, address, 7U};
    const nx_i2c_port_t controller{&nx_stm32f1_i2c_ops, &state};
    const nx_i2c_endpoint_t face{&nx_stm32f1_i2c_endpoint_ops, &addressed};

    void use_ten_bit() {
        bus.ten_bit = true;
        addressed.address = long_address;
        addressed.address_bits = 10U;
    }

    void SetUp() override {
        bus = {};
        bus.peer = address;
        I2C1->CR1 = 0U;
        I2C1->CR2 = 0U;
        I2C1->SR1 = 0U;
        I2C1->SR2 = 0U;
        RCC->APB1RSTR = 0U;
        RCC->APB1ENR = 0U;
        RCC->APB2ENR = 0U;
        RCC->CFGR = 0U;
        AFIO->MAPR = 0U;
        GPIOB->CRL = UINT32_C(0x44444444);
        GPIOB->IDR = lines;
        GPIOB->ODR = 0U;
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_prepare(&state, 8000000U, 80000U));
    }
};

TEST_F(F103I2C, At24c02RetriesAddressNackAfterStopWithoutReplayingTheWrite) {
    bus.peer = NX_AT24C02_ADDRESS;
    addressed.address = bus.peer;
    bus.read_length = 1U;
    bus.nack_address_index = 2U;
    const auto resets = bus.resets;
    expect_at24c02_write_cycle(&face);
    EXPECT_EQ(3U, bus.starts);
    EXPECT_EQ(3U, bus.stops);
    EXPECT_EQ(1U, bus.reads);
    EXPECT_EQ(2U, bus.bytes_sent);
    EXPECT_EQ(resets, bus.resets);
}

TEST_F(F103I2C, At24c02RetainsUncertainWriteUntilRecoverThenSync) {
    bus.peer = NX_AT24C02_ADDRESS;
    addressed.address = bus.peer;
    bus.read_length = 1U;
    bus.hold_stop = true;
    expect_at24c02_write_recovery(&face, &controller, bus.hold_stop);
    EXPECT_EQ(2U, bus.starts);
    EXPECT_EQ(2U, bus.stops);
    EXPECT_EQ(2U, bus.bytes_sent);
    EXPECT_EQ(1U, bus.reads);
}

TEST_F(F103I2C, BusErrorWithAddressNackOrAtStopBlocksUntilRecovery) {
    const uint8_t data = 8U;
    auto message = nx_i2c_message_write(&data, 1U);
    size_t progress = 0U;
    const auto transfer = [&] {
        return nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 100U,
                                           &progress);
    };
    constexpr std::array<uint32_t, 2> errors{I2C_SR1_BERR, I2C_SR1_OVR};
    for (uint32_t error : errors) {
        for (bool at_stop : {false, true}) {
            SCOPED_TRACE(error);
            SCOPED_TRACE(at_stop);
            const auto starts = bus.starts;
            const auto stops = bus.stops;
            bus.nack_address_index = starts + 1U;
            bus.address_error = at_stop ? 0U : error;
            bus.stop_error = at_stop ? error : 0U;
            EXPECT_EQ(NX_ERROR_IO, transfer());
            EXPECT_EQ(0U, progress);
            EXPECT_EQ(stops + 1U, bus.stops);
            EXPECT_EQ(0U, I2C1->SR1 & (I2C_SR1_AF | error));
            bus.address_error = bus.stop_error = 0U;
            EXPECT_EQ(NX_ERROR_STATE, transfer());
            EXPECT_EQ(starts + 1U, bus.starts);
            ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(&controller));
            ASSERT_EQ(NX_SUCCESS, transfer());
            EXPECT_EQ(1U, progress);
        }
    }
}

TEST_F(F103I2C, LostArbitrationWithAddressNackAndBusErrorForbidsStop) {
    const uint8_t data = 8U;
    auto message = nx_i2c_message_write(&data, 1U);
    bus.nack_address_index = 1U;
    bus.address_error = I2C_SR1_ARLO | I2C_SR1_BERR;
    size_t progress = 0U;
    EXPECT_EQ(NX_ERROR_ARBITRATION,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 100U,
                                          &progress));
    EXPECT_EQ(0U, bus.stops);
    EXPECT_EQ(0U, progress);
    EXPECT_EQ(NX_ERROR_STATE,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 100U,
                                          &progress));
    EXPECT_EQ(1U, bus.starts);
    EXPECT_EQ(NX_SUCCESS, nx_i2c_port_recover(&controller));
}

TEST_F(F103I2C, AddressNackWithoutMasterCannotProveStopOrAllowReuse) {
    const uint8_t data = 8U;
    auto message = nx_i2c_message_write(&data, 1U);
    bus.nack_address_index = 1U;
    bus.lose_master_on_nack = true;
    size_t progress = 0U;
    const auto transfer = [&] {
        return nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 100U,
                                           &progress);
    };
    EXPECT_EQ(NX_ERROR_NACK, transfer());
    EXPECT_EQ(0U, bus.stops);
    EXPECT_EQ(0U, progress);
    EXPECT_EQ(NX_ERROR_STATE, transfer());
    EXPECT_EQ(1U, bus.starts);
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(&controller));
    EXPECT_EQ(NX_SUCCESS, transfer());
}

TEST_F(F103I2C, MissingMasterBeforeFinalWriteStopCannotReportSuccess) {
    bus.lose_master_after_tx = true;
    const uint8_t data = 8U;
    nx_i2c_message_t message = nx_i2c_message_write(&data, 1U);
    size_t progress = 0U;
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_endpoint_transaction(
                               &face, &message, 1U, bus.now + 100U, &progress));
    EXPECT_EQ(1U, progress);
    EXPECT_EQ(0U, bus.stops);
    EXPECT_EQ(NX_ERROR_STATE,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 100U,
                                          &progress));
}

TEST_F(F103I2C, SupportsWriteRepeatedStartAndShortReads) {
    ASSERT_TRUE(nx_i2c_endpoint_on_port(&face, &controller));
    EXPECT_EQ(50U, I2C1->CCR);
    ASSERT_EQ(9U, I2C1->TRISE);
    const uint8_t index = 5U;
    for (size_t length : {1U, 2U, 3U, 4U}) {
        std::array<uint8_t, 4> output{};
        nx_i2c_message_t messages[] = {
            nx_i2c_message_write(&index, 1U),
            nx_i2c_message_read(output.data(), length)};
        const auto before = bus.reads;
        bus.read_length = length;
        size_t progress = 0U;
        ASSERT_EQ(NX_SUCCESS,
                  nx_i2c_endpoint_transaction(&face, messages, 2U,
                                              bus.now + 500U, &progress));
        EXPECT_EQ(length + 1U, progress);
        for (size_t i = 0; i < length; ++i) {
            EXPECT_EQ(static_cast<uint8_t>(0x30U + before + i), output[i]);
        }
        EXPECT_EQ(lines, GPIOB->ODR & lines);
    }
    EXPECT_EQ(8U, bus.starts);
    EXPECT_EQ(4U, bus.stops);
    EXPECT_EQ(5U, bus.holds);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_i2c_close(&state));
    EXPECT_EQ(0U, RCC->APB1ENR);
    EXPECT_EQ(0U, RCC->APB2ENR);
    EXPECT_EQ(UINT32_C(0x44444444), GPIOB->CRL);
}

TEST_F(F103I2C, PreservesAddressAndConsecutiveRestartAfterRead) {
    uint8_t input[2]{};
    const uint8_t output = 0x65U;
    nx_i2c_message_t messages[] = {nx_i2c_message_read(input, sizeof(input)),
                                   nx_i2c_message_write(&output, 1U)};
    bus.read_length = sizeof(input);
    size_t progress = 0U;
    EXPECT_EQ(NX_SUCCESS, nx_i2c_endpoint_transaction(
                              &face, messages, 2U, bus.now + 100U, &progress));
    EXPECT_EQ(2U, bus.starts);
    EXPECT_EQ(1U, bus.stops);
    EXPECT_EQ(3U, progress);
    EXPECT_EQ(0x30U, input[0]);
    EXPECT_EQ(0x31U, input[1]);
}

TEST_F(F103I2C, RejectsMisroutedPinsClockAndAliasedProgress) {
    uint8_t data = 1U;
    nx_i2c_message_t message = nx_i2c_message_write(&data, 1U);
    const auto writes = bus.writes;
    auto* aliased = reinterpret_cast<size_t*>(&message);
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 100U,
                                          aliased));
    EXPECT_EQ(writes, bus.writes);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_close(&state));
    EXPECT_EQ(NX_ERROR_UNSUPPORTED,
              nx_stm32f1_i2c_prepare(&state, 8000000U, 100000U));
    EXPECT_EQ(0U, RCC->APB1ENR);
    AFIO->MAPR = AFIO_MAPR_I2C1_REMAP;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_i2c_prepare(&state, 8000000U, 80000U));
    EXPECT_EQ(static_cast<uint32_t>(AFIO_MAPR_I2C1_REMAP), AFIO->MAPR);
    EXPECT_EQ(0U, RCC->APB2ENR);
}

TEST_F(F103I2C, ArbitrationLossNeverIssuesStopAndNackReportsSubmittedBytes) {
    uint8_t data[2] = {0U, 1U};
    nx_i2c_message_t message = nx_i2c_message_write(data, sizeof(data));
    size_t progress = 8U;
    bus.arbitration = true;
    ASSERT_EQ(NX_ERROR_ARBITRATION,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 200U,
                                          &progress));
    EXPECT_EQ(0U, progress);
    EXPECT_EQ(0U, bus.stops);
    bus.arbitration = false;
    bus.nack_tx_index = 2U;
    ASSERT_EQ(NX_ERROR_NACK,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 200U,
                                          &progress));
    EXPECT_EQ(2U, progress);
    EXPECT_EQ(1U, bus.stops);
}

TEST_F(F103I2C, StartTimeoutResetsLocalControllerThenNeedsExplicitRecovery) {
    uint8_t data = 1U;
    nx_i2c_message_t message = nx_i2c_message_write(&data, 1U);
    size_t progress = 7U;
    bus.lose_start = true;
    ASSERT_EQ(NX_ERROR_TIMEOUT,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 20U,
                                          &progress));
    EXPECT_EQ(0U, progress);
    EXPECT_EQ(1U, bus.resets);
    EXPECT_EQ(0U, bus.stops);
    ASSERT_EQ(NX_ERROR_STATE,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 20U,
                                          &progress));
    bus.lose_start = false;
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(&controller));
    ASSERT_EQ(NX_SUCCESS, nx_i2c_endpoint_transaction(
                              &face, &message, 1U, bus.now + 20U, &progress));
}

TEST_F(F103I2C, BusyAndStuckBusNeverDriveRecoveryClocks) {
    I2C1->SR2 = I2C_SR2_BUSY;
    bus.false_busy = true;
    uint8_t data = 1U;
    nx_i2c_message_t message = nx_i2c_message_write(&data, 1U);
    size_t progress = 0U;
    const auto writes = bus.writes;
    EXPECT_EQ(NX_ERROR_BUSY,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 20U,
                                          &progress));
    EXPECT_EQ(writes, bus.writes);
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_port_recover(&controller));
    GPIOB->IDR &= ~sda;
    const auto resets = bus.resets;
    EXPECT_EQ(NX_ERROR_BUSY, nx_i2c_port_recover(&controller));
    EXPECT_EQ(resets, bus.resets);
    EXPECT_EQ(0U, bus.holds);
    EXPECT_EQ(0U, bus.starts);
    EXPECT_EQ(0U, bus.stops);
}

TEST_F(F103I2C, ExclusiveRecoverSamplesErrataSequenceBeforeLocalReset) {
    const nx_i2c_port_t exclusive{&nx_stm32f1_i2c_exclusive_ops, &state};
    EXPECT_TRUE(nx_i2c_endpoint_on_port(&face, &exclusive));

    bus.observe_recovery = true;
    bus.false_busy = true;
    I2C1->SR2 = I2C_SR2_BUSY;
    const uint8_t data = 1U;
    nx_i2c_message_t message = nx_i2c_message_write(&data, 1U);
    size_t progress = 0U;
    EXPECT_EQ(NX_ERROR_BUSY,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 20U,
                                          &progress));
    EXPECT_EQ(0U, bus.edge_count);
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(&exclusive));
    EXPECT_EQ(recovery_edges.size(), bus.edge_count);
    EXPECT_EQ(recovery_edges, bus.gpio_edges);
    const std::array<uint32_t, 5> samples{lines, scl, 0U, scl, lines};
    EXPECT_EQ(samples.size(), bus.sample_count);
    EXPECT_EQ(samples, bus.gpio_samples);
    EXPECT_EQ(1U, bus.resets);
    EXPECT_EQ(0U, I2C1->SR2 & I2C_SR2_BUSY);
    EXPECT_EQ(i2c_open_drain, GPIOB->CRL & pad_fields);
    EXPECT_EQ(0U, bus.starts + bus.stops);

    bus.observe_recovery = false;
    bus.reentrant_recovery = &exclusive;
    ASSERT_EQ(NX_SUCCESS, nx_i2c_endpoint_transaction(
                              &face, &message, 1U, bus.now + 20U, &progress));
    EXPECT_EQ(1U, progress);
    EXPECT_EQ(NX_ERROR_BUSY, bus.reentrant_result);
}

TEST_F(F103I2C, ExclusiveRecoverRefusesStuckBusAndReleasesFailedTransition) {
    const nx_i2c_port_t exclusive{&nx_stm32f1_i2c_exclusive_ops, &state};
    bus.observe_recovery = true;
    bus.false_busy = true;
    bus.externally_low = sda;
    I2C1->SR2 = I2C_SR2_BUSY;
    GPIOB->IDR = scl;
    const auto writes = bus.writes;
    EXPECT_EQ(NX_ERROR_BUSY, nx_i2c_port_recover(&exclusive));
    EXPECT_EQ(writes, bus.writes);
    EXPECT_EQ(0U, bus.edge_count);

    bus.externally_low = 0U;
    GPIOB->IDR = lines;
    bus.block_scl_release = true;
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_port_recover(&exclusive));
    EXPECT_TRUE(bus.false_busy);
    EXPECT_EQ(0U, bus.resets);
    EXPECT_EQ(lines, GPIOB->ODR & lines);
    EXPECT_EQ(i2c_open_drain, GPIOB->CRL & pad_fields);
    EXPECT_EQ(0U, I2C1->CR1 & I2C_CR1_PE);

    bus = {};
    bus.observe_recovery = true;
    bus.false_busy = true;
    I2C1->SR2 = I2C_SR2_BUSY;
    GPIOB->IDR = lines;
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(&exclusive));
    EXPECT_EQ(recovery_edges, bus.gpio_edges);
}

TEST_F(F103I2C, ExclusiveRecoveryRetainsFaultUntilMuxIsRestored) {
    const nx_i2c_port_t exclusive{&nx_stm32f1_i2c_exclusive_ops, &state};
    bus.observe_recovery = true;
    bus.block_i2c_mux = true;
    bus.false_busy = true;
    I2C1->SR2 = I2C_SR2_BUSY;

    ASSERT_EQ(NX_ERROR_IO, nx_i2c_port_recover(&exclusive));
    ASSERT_EQ(recovery_edges, bus.gpio_edges);
    ASSERT_FALSE(bus.false_busy);
    ASSERT_NE(i2c_open_drain, GPIOB->CRL & pad_fields);
    ASSERT_EQ(0U, bus.resets);

    I2C1->SR2 = 0U;
    const auto pulls = bus.recovery_pulls;
    EXPECT_NE(NX_SUCCESS, nx_i2c_port_recover(&exclusive));
    EXPECT_EQ(0U, I2C1->CR1 & I2C_CR1_PE);
    EXPECT_EQ(0U, bus.resets);
    EXPECT_EQ(pulls, bus.recovery_pulls);

    const uint8_t data = 1U;
    nx_i2c_message_t message = nx_i2c_message_write(&data, 1U);
    size_t progress = 0U;
    const auto writes = bus.writes;
    EXPECT_EQ(NX_ERROR_STATE,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 20U,
                                          &progress));
    EXPECT_EQ(writes, bus.writes);

    bus.block_i2c_mux = false;
    bus.externally_low = sda;
    GPIOB->IDR = scl;
    EXPECT_EQ(NX_ERROR_BUSY, nx_i2c_port_recover(&exclusive));
    EXPECT_EQ(pulls, bus.recovery_pulls);
    EXPECT_EQ(0U, bus.resets);

    bus.externally_low = 0U;
    GPIOB->IDR = lines;
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(&exclusive));
    EXPECT_EQ(i2c_open_drain, GPIOB->CRL & pad_fields);
    EXPECT_EQ(lines, GPIOB->ODR & lines);
    EXPECT_EQ(pulls, bus.recovery_pulls);
    EXPECT_EQ(1U, bus.resets);
}

TEST_F(F103I2C, StopTimeoutRetainsFaultAfterAllPayloadBytes) {
    const uint8_t data = 8U;
    nx_i2c_message_t message = nx_i2c_message_write(&data, 1U);
    size_t progress = 0U;
    bus.hold_stop = true;
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_endpoint_transaction(
                               &face, &message, 1U, bus.now + 100U, &progress));
    EXPECT_EQ(1U, progress);
    EXPECT_EQ(1U, bus.stops);
    EXPECT_EQ(1U, bus.resets);
    EXPECT_EQ(NX_ERROR_STATE,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 100U,
                                          &progress));
}

TEST_F(F103I2C, LateBusErrorDuringLastReadCannotReportSuccess) {
    uint8_t data = 0U;
    nx_i2c_message_t message = nx_i2c_message_read(&data, 1U);
    size_t progress = 0U;
    bus.read_length = 1U;
    bus.late_error = I2C_SR1_BERR;
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_endpoint_transaction(
                               &face, &message, 1U, bus.now + 100U, &progress));
    EXPECT_EQ(1U, progress);
    EXPECT_EQ(0U, I2C1->SR1 & I2C_SR1_BERR);
}

TEST_F(F103I2C, LateArbitrationLossForbidsFurtherControlWrites) {
    uint8_t data = 0U;
    nx_i2c_message_t message = nx_i2c_message_read(&data, 1U);
    size_t progress = 0U;
    bus.read_length = 1U;
    bus.late_error = I2C_SR1_ARLO;
    EXPECT_EQ(NX_ERROR_ARBITRATION,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 100U,
                                          &progress));
    EXPECT_EQ(0U, bus.controls_after_loss);
    EXPECT_EQ(0U, I2C1->SR1 & I2C_SR1_ARLO);
}

TEST_F(F103I2C, KeepsPeripheralInResetWhileExternalLineRemainsLow) {
    GPIOB->IDR &= ~sda;
    EXPECT_EQ(NX_ERROR_IO, nx_stm32f1_i2c_close(&state));
    EXPECT_EQ(static_cast<uint32_t>(I2C_CR1_SWRST), I2C1->CR1);
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_I2C1EN);
    GPIOB->IDR |= sda;
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_i2c_close(&state));
    EXPECT_EQ(0U, RCC->APB1ENR & RCC_APB1ENR_I2C1EN);
}

TEST_F(F103I2C, TenBitStandaloneReadUsesWriteHeaderLowAndRepeatedReadHeader) {
    use_ten_bit();
    uint8_t output[2]{};
    bus.read_length = sizeof(output);
    auto message = nx_i2c_message_read(output, sizeof(output));
    size_t progress = 99U;
    ASSERT_EQ(NX_SUCCESS, nx_i2c_endpoint_transaction(
                              &face, &message, 1U, bus.now + 400U, &progress));
    EXPECT_EQ(2U, progress);
    EXPECT_EQ(2U, bus.starts);
    EXPECT_EQ(1U, bus.stops);
    EXPECT_EQ(3U, bus.address_count);
    EXPECT_EQ(long_write, bus.address_bytes[0]);
    EXPECT_EQ(0xabU, bus.address_bytes[1]);
    EXPECT_EQ(long_read, bus.address_bytes[2]);
    EXPECT_EQ(0x30U, output[0]);
    EXPECT_EQ(0x31U, output[1]);
}

TEST_F(F103I2C, TenBitCombinedWriteReadDoesNotRepeatTheLowAddress) {
    use_ten_bit();
    const uint8_t offset = 5U;
    uint8_t output = 0U;
    bus.read_length = 1U;
    nx_i2c_message_t messages[] = {nx_i2c_message_write(&offset, 1U),
                                   nx_i2c_message_read(&output, 1U)};
    size_t progress = 99U;
    ASSERT_EQ(NX_SUCCESS, nx_i2c_endpoint_transaction(
                              &face, messages, 2U, bus.now + 400U, &progress));
    EXPECT_EQ(2U, progress);
    EXPECT_EQ(2U, bus.starts);
    EXPECT_EQ(1U, bus.stops);
    EXPECT_EQ(3U, bus.address_count);
    EXPECT_EQ(long_write, bus.address_bytes[0]);
    EXPECT_EQ(0xabU, bus.address_bytes[1]);
    EXPECT_EQ(long_read, bus.address_bytes[2]);
}

TEST_F(F103I2C, TenBitAddressNacksNeverCountAsPayloadBytes) {
    use_ten_bit();
    uint8_t output = 0U;
    bus.read_length = 1U;
    auto message = nx_i2c_message_read(&output, 1U);
    for (const uint32_t rejection : {1U, 2U, 3U}) {
        bus.address_count = 0U;
        bus.nack_address_index = rejection;
        size_t progress = 91U;
        EXPECT_EQ(NX_ERROR_NACK,
                  nx_i2c_endpoint_transaction(&face, &message, 1U,
                                              bus.now + 400U, &progress));
        EXPECT_EQ(rejection, bus.address_count);
        EXPECT_EQ(0U, progress);
    }
    EXPECT_EQ(3U, bus.stops);
}

TEST_F(F103I2C, TenBitRepeatedStartTimeoutAndArbitrationLossAreIndependent) {
    use_ten_bit();
    uint8_t output = 0U;
    bus.read_length = 1U;
    auto message = nx_i2c_message_read(&output, 1U);
    size_t progress = 99U;
    bus.arbitration_address_index = 3U;
    ASSERT_EQ(NX_ERROR_ARBITRATION,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 400U,
                                          &progress));
    EXPECT_EQ(0U, bus.stops);
    bus.arbitration_address_index = 0U;
    bus.address_count = 0U;
    bus.lost_start_index = bus.starts + 2U;
    ASSERT_EQ(NX_ERROR_TIMEOUT,
              nx_i2c_endpoint_transaction(&face, &message, 1U, bus.now + 40U,
                                          &progress));
    EXPECT_EQ(1U, bus.resets);
    EXPECT_EQ(0U, bus.stops);
    EXPECT_EQ(0U, progress);
}
