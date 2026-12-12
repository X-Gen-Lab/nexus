/**
 * \file            i2c_test.cpp
 * \brief           GD32 I2C0 polling against the selected SPL and modelled bus
 * events \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/i2c/instance.h"
#if defined(GD32F403)
#include "gd32f403_gpio.h"
#include "gd32f403_i2c.h"
#include "gd32f403_rcu.h"
#else
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_i2c.h"
#include "gd32f4xx_rcu.h"
#endif
#include "nexus/arch/arch.h"
#if defined(NX_GD32_SMBUS_HOST)
#include "nexus/components/smbus.h"
#include "nexus/soc/gd32_smbus_host.h"
#endif
}
#if !defined(NX_GD32_SMBUS_HOST)
#include "../at24c02_polling.h"
#endif
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <vector>

namespace {
#if defined(GD32F403)
constexpr uint32_t pclk = 8000000U;
constexpr uint8_t peer = 0x50U;
constexpr auto prepare_bus = nx_gd403_i2c_prepare;
#if defined(NX_GD32_SMBUS_HOST)
constexpr auto close_bus = nx_gd403_i2c_close;
#endif
#else
constexpr uint32_t pclk = 16000000U;
constexpr uint8_t peer = 0x52U;
constexpr auto prepare_bus = nx_gd32_i2c_prepare;
#if defined(NX_GD32_SMBUS_HOST)
constexpr auto close_bus = nx_gd32_i2c_close;
#endif
#endif
#if defined(NX_GD32_SMBUS_HOST)
constexpr uint32_t idle_control =
    I2C_CTL0_I2CEN | I2C_CTL0_SMBEN | I2C_CTL0_SMBSEL;
#else
constexpr uint32_t idle_control = I2C_CTL0_I2CEN;
#endif
struct Bus {
    uint64_t now{};
    unsigned stop_ticks{}, stops{}, released{}, resets{}, reads{};
    uint32_t address_errors{}, stop_errors{}, clear_errors{};
    unsigned nack_data{}, nack_address{}, stall_address{}, fail_after_reads{},
        stall_after_reads{};
    bool masked{}, receiver{}, lose_arbitration{}, foreign{}, stall_stop{},
        bad_reset{}, lose_master_after_tx{}, hold_nack{};
    std::vector<bool> start_poap, address_ack, address_poap, read_ack;
    std::vector<unsigned> reads_at_finish;
    std::vector<uint32_t> addresses, bytes;
#if defined(NX_GD32_SMBUS_HOST)
    std::vector<uint8_t> reply;
    uint32_t alert_events{}, late_errors{};
    bool hold_clock{}, lose_gate_after_address{}, gate_after_sample{},
        reset_after_clear{}, relatch{};
#endif
};
Bus wire;

class Gd32I2c : public testing::Test {
  protected:
    nx_gd32_i2c_t owner{};
    nx_gd32_i2c_endpoint_t child{&owner, peer, 7};
    nx_i2c_port_t bus{&nx_gd32_i2c_ops, &owner};
    nx_i2c_endpoint_t device{&nx_gd32_i2c_endpoint_ops, &child};
    uint8_t output[8]{};
    const uint8_t input[3]{0x32, 0x00, 0xaa};
    size_t count{99};
    void* peripheral{MAP_FAILED};
    void* cortex{MAP_FAILED};

    void SetUp() override {
        peripheral =
            mmap(reinterpret_cast<void*>(0x40000000U), 0x30000,
                 PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        cortex = mmap(reinterpret_cast<void*>(SCS_BASE), 0x1000,
                      PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_NE(peripheral, MAP_FAILED);
        ASSERT_NE(cortex, MAP_FAILED);
        wire = {};
#if !defined(GD32F403)
        RCU_AHB1EN = RCU_AHB1EN_PBEN;
#endif
        GPIO_ISTAT(GPIOB) = GPIO_PIN_6 | GPIO_PIN_7;
    }
    void TearDown() override {
        if (peripheral != MAP_FAILED) {
            EXPECT_EQ(munmap(peripheral, 0x30000), 0);
        }
        if (cortex != MAP_FAILED) {
            EXPECT_EQ(munmap(cortex, 0x1000), 0);
        }
    }
    void prepare() {
        ASSERT_EQ(prepare_bus(&owner, pclk, 100000), NX_SUCCESS);
    }
    nx_result_t transfer(nx_i2c_message_t* messages, size_t length,
                         uint64_t deadline = 200) {
        return nx_i2c_endpoint_transaction(&device, messages, length, deadline,
                                           &count);
    }
};
} /* namespace */

extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return wire.masked;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t saved{static_cast<uint32_t>(wire.masked)};
    wire.masked = true;
    return saved;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t saved) {
    wire.masked = saved.value != 0;
}
#if defined(NX_GD32_SMBUS_HOST)
extern "C" bool __real_nx_gd32_smbus_alert_low(void);
extern "C" bool __wrap_nx_gd32_smbus_alert_low(void) {
    bool result = __real_nx_gd32_smbus_alert_low();
    if (wire.gate_after_sample)
        RCU_APB1EN &= ~static_cast<uint32_t>(RCU_APB1EN_I2C0EN);
    return result;
}
#endif
extern "C" void nx_arch_dsb(void) {
    /* STAT0 errors are W0C. Model an error concurrent with clearing AERR. */
    constexpr uint32_t clear_ack = I2C_STAT0_BERR | I2C_STAT0_LOSTARB |
                                   I2C_STAT0_OUERR | I2C_STAT0_PECERR |
                                   I2C_STAT0_SMBTO | I2C_STAT0_SMBALT;
    if (I2C_STAT0(I2C0) == clear_ack) {
        I2C_STAT0(I2C0) = (wire.clear_errors & clear_ack) |
                          (wire.hold_nack ? I2C_STAT0_AERR : 0U);
    }
#if defined(NX_GD32_SMBUS_HOST)
    constexpr uint32_t preserved = I2C_STAT0_BERR | I2C_STAT0_LOSTARB |
                                   I2C_STAT0_AERR | I2C_STAT0_OUERR |
                                   I2C_STAT0_PECERR | I2C_STAT0_SMBTO;
    if (I2C_STAT0(I2C0) == preserved && wire.alert_events) {
        I2C_STAT0(I2C0) = (wire.alert_events | wire.late_errors) & preserved;
        wire.alert_events = 0;
        if (wire.reset_after_clear)
            RCU_APB1RST |= RCU_APB1RST_I2C0RST;
        if (wire.relatch)
            I2C_STAT0(I2C0) |= I2C_STAT0_SMBALT;
    }
#endif
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    EXPECT_FALSE(wire.masked);
    if (wire.stop_ticks && !wire.stall_stop && --wire.stop_ticks == 0U) {
        I2C_CTL0(I2C0) &= ~static_cast<uint32_t>(I2C_CTL0_STOP);
        I2C_STAT1(I2C0) = wire.foreign ? I2C_STAT1_I2CBSY : 0U;
        I2C_STAT0(I2C0) |= wire.stop_errors;
        ++wire.released;
    }
    return ++wire.now;
}
extern "C" void __real_i2c_deinit(uint32_t);
extern "C" void __real_i2c_start_on_bus(uint32_t);
extern "C" void __real_i2c_stop_on_bus(uint32_t);
extern "C" void __real_i2c_master_addressing(uint32_t, uint32_t, uint32_t);
extern "C" void __real_i2c_flag_clear(uint32_t, i2c_flag_enum);
extern "C" void __real_i2c_data_transmit(uint32_t, uint8_t);
extern "C" uint8_t __real_i2c_data_receive(uint32_t);

extern "C" void __wrap_i2c_deinit(uint32_t base) {
    __real_i2c_deinit(base);
    ++wire.resets;
    if (!wire.bad_reset) {
        I2C_CTL0(base) = 0;
        I2C_CTL1(base) = 0;
        I2C_STAT0(base) = 0;
        I2C_SADDR0(base) = 0U;
        I2C_SADDR1(base) = 0U;
        I2C_STAT1(base) = wire.foreign ? I2C_STAT1_I2CBSY : 0U;
        wire.stop_ticks = 0;
    }
}
extern "C" void __wrap_i2c_start_on_bus(uint32_t base) {
    wire.start_poap.push_back((I2C_CTL0(base) & I2C_CTL0_POAP) != 0U);
    if (wire.start_poap.size() > 1)
        wire.reads_at_finish.push_back(wire.reads);
    __real_i2c_start_on_bus(base);
    I2C_CTL0(base) &= ~static_cast<uint32_t>(I2C_CTL0_START);
    I2C_STAT1(base) = I2C_STAT1_MASTER | I2C_STAT1_I2CBSY;
    I2C_STAT0(base) |= I2C_STAT0_SBSEND;
}
extern "C" void __wrap_i2c_stop_on_bus(uint32_t base) {
    EXPECT_NE(I2C_STAT1(base) & I2C_STAT1_MASTER, 0U);
    __real_i2c_stop_on_bus(base);
    ++wire.stops;
    wire.reads_at_finish.push_back(wire.reads);
    wire.stop_ticks = 3;
}
extern "C" void __wrap_i2c_master_addressing(uint32_t base, uint32_t addr,
                                             uint32_t direction) {
    __real_i2c_master_addressing(base, addr, direction);
    wire.addresses.push_back(static_cast<uint32_t>(I2C_DATA(base)));
    wire.receiver = direction == I2C_RECEIVER;
    I2C_STAT0(base) = I2C_STAT0_ADDSEND;
    if (wire.nack_address == wire.addresses.size())
        I2C_STAT0(base) = I2C_STAT0_AERR | wire.address_errors;
    if (wire.stall_address == wire.addresses.size())
        I2C_STAT0(base) = 0;
#if defined(NX_GD32_SMBUS_HOST)
    if (wire.lose_gate_after_address)
        RCU_APB1EN &= ~static_cast<uint32_t>(RCU_APB1EN_I2C0EN);
    if (wire.hold_clock) {
        I2C_STAT0(base) = I2C_STAT0_SMBTO;
        I2C_CTL0(base) |= I2C_CTL0_STOP;
        wire.stop_ticks = 3;
    }
#endif
    if (wire.lose_arbitration) {
        I2C_STAT1(base) = I2C_STAT1_I2CBSY;
        I2C_STAT0(base) = I2C_STAT0_LOSTARB | I2C_STAT0_AERR;
        wire.foreign = true;
    }
}
extern "C" void __wrap_i2c_flag_clear(uint32_t base, i2c_flag_enum flag) {
    __real_i2c_flag_clear(base, flag);
    if (flag == I2C_FLAG_ADDSEND) {
        wire.address_ack.push_back((I2C_CTL0(base) & I2C_CTL0_ACKEN) != 0U);
        wire.address_poap.push_back((I2C_CTL0(base) & I2C_CTL0_POAP) != 0U);
        if (wire.receiver) {
            EXPECT_TRUE(wire.masked);
        }
        I2C_STAT0(base) =
            wire.receiver ? I2C_STAT0_RBNE | I2C_STAT0_BTC : I2C_STAT0_TBE;
    }
}
extern "C" void __wrap_i2c_data_transmit(uint32_t base, uint8_t data) {
    __real_i2c_data_transmit(base, data);
    wire.bytes.push_back(static_cast<uint32_t>(I2C_DATA(base)));
    I2C_STAT0(base) = I2C_STAT0_TBE | I2C_STAT0_BTC;
    if (wire.lose_master_after_tx)
        I2C_STAT1(base) = I2C_STAT1_I2CBSY;
    if (wire.nack_data == wire.bytes.size())
        I2C_STAT0(base) |= I2C_STAT0_AERR;
}
extern "C" uint8_t __wrap_i2c_data_receive(uint32_t base) {
    EXPECT_NE(I2C_STAT0(base) & I2C_STAT0_RBNE, 0U);
    wire.read_ack.push_back((I2C_CTL0(base) & I2C_CTL0_ACKEN) != 0U);
#if defined(NX_GD32_SMBUS_HOST)
    if (!wire.reply.empty()) {
        EXPECT_LT(wire.reads, wire.reply.size());
        I2C_DATA(base) = wire.reply.at(wire.reads++);
    } else
#endif
        I2C_DATA(base) = 0x40U + wire.reads++;
    uint8_t data = __real_i2c_data_receive(base);
    if (wire.stall_after_reads && wire.reads == wire.stall_after_reads)
        I2C_STAT0(base) = I2C_STAT0_RBNE;
    if (wire.fail_after_reads && wire.reads == wire.fail_after_reads)
        I2C_STAT0(base) = I2C_STAT0_OUERR;
    return data;
}

TEST_F(Gd32I2c, CombinedWriteReadUsesRepeatedStartAndOneSettledStop) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    EXPECT_TRUE(nx_i2c_endpoint_on_port(&device, &bus));
    EXPECT_EQ(I2C_CKCFG(I2C0), pclk / 200000U);
    EXPECT_EQ(I2C_RT(I2C0), pclk / 1000000U + 1U);
    EXPECT_EQ(I2C_CTL1(I2C0), pclk / 1000000U);
    nx_i2c_message_t messages[]{nx_i2c_message_write(input, 1),
                                nx_i2c_message_read(output, 2)};
    ASSERT_EQ(transfer(messages, 2), NX_SUCCESS);
    EXPECT_EQ(count, 3U);
    EXPECT_EQ(wire.addresses,
              (std::vector<uint32_t>{peer * 2U, peer * 2U + 1U}));
    EXPECT_EQ(wire.bytes, (std::vector<uint32_t>{0x32}));
    EXPECT_EQ(wire.start_poap, (std::vector<bool>{false, true}));
    EXPECT_EQ(wire.address_ack, (std::vector<bool>{true, false}));
    EXPECT_EQ(wire.address_poap, wire.start_poap);
    EXPECT_EQ(wire.reads_at_finish, (std::vector<unsigned>{0, 0}));
    EXPECT_EQ(output[0], 0x40);
    EXPECT_EQ(output[1], 0x41);
    EXPECT_EQ(wire.stops, 1U);
    EXPECT_EQ(wire.released, 1U);
    EXPECT_EQ(I2C_CTL0(I2C0), idle_control);
}
TEST_F(Gd32I2c, OneTwoThreeAndFiveByteReceiveTailsRespectSolutionB) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    uint8_t a[1]{}, b[2]{}, c[3]{}, d[5]{};
    nx_i2c_message_t messages[]{
        nx_i2c_message_read(a, 1), nx_i2c_message_read(b, 2),
        nx_i2c_message_read(c, 3), nx_i2c_message_read(d, 5)};
    ASSERT_EQ(transfer(messages, 4), NX_SUCCESS);
    EXPECT_EQ(count, 11U);
    EXPECT_EQ(wire.start_poap, (std::vector<bool>{false, true, false, false}));
    EXPECT_EQ(wire.address_poap, wire.start_poap);
    EXPECT_EQ(wire.address_ack, (std::vector<bool>{false, false, true, true}));
    EXPECT_EQ(wire.reads_at_finish, (std::vector<unsigned>{0, 1, 4, 9}));
    EXPECT_EQ(wire.read_ack,
              (std::vector<bool>{false, false, false, false, false, false, true,
                                 true, false, false, false}));
    EXPECT_EQ(wire.stops, 1U);
    EXPECT_EQ(d[4], 0x4a);
}

#if !defined(NX_GD32_SMBUS_HOST)
TEST_F(Gd32I2c, At24c02RetriesAddressNackAfterStopWithoutReplayingTheWrite) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    child.address = NX_AT24C02_ADDRESS;
    wire.nack_address = 2U;
    const auto resets = wire.resets;
    expect_at24c02_write_cycle(&device);
    EXPECT_EQ(wire.addresses, (std::vector<uint32_t>{0xa0U, 0xa1U, 0xa1U}));
    EXPECT_EQ(wire.bytes, (std::vector<uint32_t>{4U, 0x57U}));
    EXPECT_EQ(wire.stops, 3U);
    EXPECT_EQ(wire.released, 3U);
    EXPECT_EQ(wire.resets, resets);
    EXPECT_EQ(wire.reads, 1U);
}
TEST_F(Gd32I2c, At24c02RetainsUncertainWriteUntilRecoverThenSync) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    child.address = NX_AT24C02_ADDRESS;
    wire.stop_errors = I2C_STAT0_BERR;
    expect_at24c02_write_recovery(&device, &bus, wire.stop_errors);
    EXPECT_EQ(wire.addresses, (std::vector<uint32_t>{0xa0U, 0xa1U}));
    EXPECT_EQ(wire.bytes, (std::vector<uint32_t>{4U, 0x57U}));
    EXPECT_EQ(wire.reads, 1U);
}
#endif

TEST_F(Gd32I2c, MissingMasterBeforeFinalWriteStopCannotReportSuccess) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.lose_master_after_tx = true;
    nx_i2c_message_t msg = nx_i2c_message_write(input, 1U);
    EXPECT_EQ(NX_ERROR_IO, transfer(&msg, 1U));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0U, wire.stops);
    EXPECT_TRUE(owner.fault);
}

TEST_F(Gd32I2c, RefusedNackClearCannotReopenThePort) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.nack_address = 1U;
    wire.hold_nack = true;
    nx_i2c_message_t msg = nx_i2c_message_read(output, 1U);
    EXPECT_EQ(NX_ERROR_IO, transfer(&msg, 1U));
    EXPECT_EQ(1U, wire.released);
    EXPECT_TRUE(owner.fault);
    EXPECT_EQ(NX_ERROR_STATE, transfer(&msg, 1U));
}

TEST_F(Gd32I2c, AddressNackOnRepeatedStartReleasesPortForAnotherEndpoint) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_i2c_message_t messages[]{nx_i2c_message_write(input, 1U),
                                nx_i2c_message_read(output, 2U)};
    wire.nack_address = 2U;
    wire.foreign = true;
    const auto resets = wire.resets;
    EXPECT_EQ(NX_ERROR_NACK, transfer(messages, 2U));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(1U, wire.released);
    EXPECT_EQ(idle_control, I2C_CTL0(I2C0));
    EXPECT_EQ(0U, I2C_STAT0(I2C0) & I2C_STAT0_AERR);
    EXPECT_EQ(resets, wire.resets);
    EXPECT_FALSE(owner.fault);
    nx_gd32_i2c_endpoint_t other{&owner, 0x51U, 7U};
    nx_i2c_endpoint_t second{&nx_gd32_i2c_endpoint_ops, &other};
    EXPECT_TRUE(nx_i2c_endpoint_on_port(&second, &bus));
    EXPECT_EQ(NX_ERROR_BUSY,
              nx_i2c_endpoint_transaction(&second, messages, 1U, 200U, &count));
    EXPECT_EQ(2U, wire.addresses.size());
    wire.foreign = false;
    I2C_STAT1(I2C0) = 0U;
    EXPECT_EQ(NX_SUCCESS,
              nx_i2c_endpoint_transaction(&second, messages, 1U, 200U, &count));
    EXPECT_EQ(wire.addresses,
              (std::vector<uint32_t>{peer * 2U, peer * 2U + 1U, 0xa2U}));
    EXPECT_EQ(2U, wire.released);
}

TEST_F(Gd32I2c, AddressNackWithStalledStopRetainsRecoveryResponsibility) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.nack_address = 1U;
    wire.stall_stop = true;
    nx_i2c_message_t msg = nx_i2c_message_read(output, 1U);
    EXPECT_EQ(NX_ERROR_NACK, transfer(&msg, 1U, 20U));
    EXPECT_EQ(0U, count);
    EXPECT_EQ(0U, wire.released);
    EXPECT_EQ(1U, wire.stops);
    EXPECT_TRUE(owner.fault);
    EXPECT_EQ(NX_ERROR_STATE, transfer(&msg, 1U));
    wire.stall_stop = false;
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(&bus));
    EXPECT_EQ(NX_SUCCESS, transfer(&msg, 1U));
    EXPECT_EQ(1U, wire.reads);
}

TEST_F(Gd32I2c, BusErrorAlongsideNackCannotBeMistakenForAnOrdinaryProbe) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.nack_address = 1U;
    wire.address_errors = I2C_STAT0_BERR;
    nx_i2c_message_t msg = nx_i2c_message_read(output, 1U);
    EXPECT_EQ(NX_ERROR_IO, transfer(&msg, 1U));
    EXPECT_EQ(NX_ERROR_STATE, transfer(&msg, 1U));
    EXPECT_TRUE(owner.fault);
}

TEST_F(Gd32I2c, ErrorOnStopReleaseCannotTurnAcknowledgedDataIntoSuccess) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.stop_errors = I2C_STAT0_BERR;
    nx_i2c_message_t msg = nx_i2c_message_write(input, 1U);
    EXPECT_EQ(NX_ERROR_IO, transfer(&msg, 1U));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(1U, wire.stops);
    EXPECT_EQ(1U, wire.released);
    EXPECT_TRUE(owner.fault);
    EXPECT_EQ(NX_ERROR_STATE, transfer(&msg, 1U));
}

TEST_F(Gd32I2c, ErrorDuringStopOrNackClearPreventsReuse) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_i2c_message_t msg = nx_i2c_message_read(output, 1U);
    for (bool during_stop : {true, false}) {
        SCOPED_TRACE(during_stop);
        wire.nack_address = static_cast<unsigned>(wire.addresses.size()) + 1U;
        wire.stop_errors = during_stop ? I2C_STAT0_BERR : 0U;
        wire.clear_errors = during_stop ? 0U : I2C_STAT0_BERR;
        EXPECT_EQ(NX_ERROR_IO, transfer(&msg, 1U));
        EXPECT_TRUE(owner.fault);
        EXPECT_EQ(NX_ERROR_STATE, transfer(&msg, 1U));
        EXPECT_EQ(NX_SUCCESS, nx_i2c_port_recover(&bus));
    }
}

TEST_F(Gd32I2c, NackStopsAndDrainsBeforeResetAndPreservesAcknowledgedProgress) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.nack_data = 2;
    nx_i2c_message_t msg = nx_i2c_message_write(input, 3);
    ASSERT_EQ(transfer(&msg, 1), NX_ERROR_NACK);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(wire.stops, 1U);
    EXPECT_EQ(wire.released, 1U);
    EXPECT_EQ(transfer(&msg, 1), NX_ERROR_STATE);
    GPIO_ISTAT(GPIOB) = GPIO_PIN_6;
    EXPECT_EQ(nx_i2c_port_recover(&bus), NX_ERROR_BUSY);
    EXPECT_EQ(wire.stops, 1U);
    GPIO_ISTAT(GPIOB) = GPIO_PIN_6 | GPIO_PIN_7;
    ASSERT_EQ(nx_i2c_port_recover(&bus), NX_SUCCESS);
    EXPECT_EQ(transfer(&msg, 1), NX_SUCCESS);
    EXPECT_EQ(count, 3U);
}
TEST_F(Gd32I2c,
       ArbitrationPreemptsOtherErrorsAndCannotGenerateStopOnForeignBus) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.lose_arbitration = true;
    nx_i2c_message_t msg = nx_i2c_message_write(input, 1);
    ASSERT_EQ(transfer(&msg, 1), NX_ERROR_ARBITRATION);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(wire.stops, 0U);
    EXPECT_EQ(nx_i2c_port_recover(&bus), NX_ERROR_BUSY);
    EXPECT_EQ(wire.stops, 0U);
    wire.foreign = false;
    ASSERT_EQ(nx_i2c_port_recover(&bus), NX_SUCCESS);
}
TEST_F(Gd32I2c, AddressNackRemainsNackIfCleanupCannotReset) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.nack_address = 1;
    wire.bad_reset = true;
    wire.stall_stop = true;
    nx_i2c_message_t msg = nx_i2c_message_read(output, 1);
    EXPECT_EQ(transfer(&msg, 1), NX_ERROR_NACK);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(wire.reads, 0U);
    EXPECT_TRUE(owner.fault);
    EXPECT_EQ(nx_i2c_port_recover(&bus), NX_ERROR_IO);
    EXPECT_TRUE(owner.fault);
    EXPECT_EQ(wire.released, 0U);
    EXPECT_EQ(wire.stops, 1U);
    EXPECT_EQ(transfer(&msg, 1U), NX_ERROR_STATE);
    wire.bad_reset = false;
    wire.stall_stop = false;
    ASSERT_EQ(nx_i2c_port_recover(&bus), NX_SUCCESS);
    EXPECT_EQ(transfer(&msg, 1U, wire.now + 100U), NX_SUCCESS);
}
TEST_F(Gd32I2c, AdmissionTimeoutAndStorageRejectionsHaveNoBusSideEffects) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_i2c_message_t msg = nx_i2c_message_read(output, 1);
    EXPECT_EQ(transfer(&msg, 1, wire.now), NX_ERROR_TIMEOUT);
    I2C_STAT1(I2C0) = I2C_STAT1_I2CBSY;
    EXPECT_EQ(transfer(&msg, 1), NX_ERROR_BUSY);
    I2C_STAT1(I2C0) = 0;
    msg = nx_i2c_message_read(reinterpret_cast<uint8_t*>(&owner), 1);
    EXPECT_EQ(transfer(&msg, 1), NX_ERROR_INVALID);
    msg = nx_i2c_message_read(reinterpret_cast<uint8_t*>(GPIOB), 1);
    EXPECT_EQ(transfer(&msg, 1), NX_ERROR_INVALID);
    msg = nx_i2c_message_read(reinterpret_cast<uint8_t*>(&count), 1);
    EXPECT_EQ(transfer(&msg, 1), NX_ERROR_INVALID);
    EXPECT_EQ(count, 99U);
    EXPECT_TRUE(wire.start_poap.empty());
}
TEST_F(Gd32I2c, LastTwoBytesAwaitFreshBtcEvenWhenRbneIsAlreadySet) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    wire.stall_after_reads = 1;
    nx_i2c_message_t msg = nx_i2c_message_read(output, 3);
    EXPECT_EQ(transfer(&msg, 1, 20), NX_ERROR_TIMEOUT);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(output[0], 0x40);
    EXPECT_EQ(output[1], 0);
    EXPECT_EQ(output[2], 0);
    EXPECT_TRUE(owner.fault);
}

TEST_F(Gd32I2c, DataOverrunReturnsOnlyBytesReadAndRequiresRecovery) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_i2c_message_t msg = nx_i2c_message_read(output, 5);
    wire.fail_after_reads = 1;
    EXPECT_EQ(transfer(&msg, 1), NX_ERROR_IO);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(output[0], 0x40);
    EXPECT_EQ(output[1], 0);
    EXPECT_EQ(wire.released, 1U);
    EXPECT_TRUE(owner.fault);
}
TEST_F(Gd32I2c,
       AddressAndStopDeadlinesKeepCompletedDataAndReleaseCallerBuffers) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_i2c_message_t msgs[]{nx_i2c_message_write(input, 1),
                            nx_i2c_message_read(output, 1)};
    wire.stall_address = 2;
    EXPECT_EQ(transfer(msgs, 2, 20), NX_ERROR_TIMEOUT);
    EXPECT_EQ(count, 1U);
    EXPECT_FALSE(owner.active);
    ASSERT_EQ(nx_i2c_port_recover(&bus), NX_SUCCESS);
    wire.stall_stop = true;
    EXPECT_EQ(transfer(msgs, 2, wire.now + 30), NX_ERROR_TIMEOUT);
    EXPECT_EQ(count, 2U);
    EXPECT_FALSE(owner.active);
    EXPECT_TRUE(owner.fault);
}
#if defined(GD32F403)
TEST_F(Gd32I2c, RemapAndHiddenActiveControllerDoNotResetForeignHardware) {
    RCU_APB2EN = RCU_APB2EN_AFEN;
    AFIO_PCF0 = AFIO_PCF0_I2C0_REMAP;
    GPIO_CTL0(GPIOB) = 0x48123456;
    EXPECT_EQ(prepare_bus(&owner, pclk, 100000U), NX_ERROR_BUSY);
    EXPECT_EQ(wire.resets, 0U);
    EXPECT_EQ(GPIO_CTL0(GPIOB), 0x48123456U);
    EXPECT_EQ(AFIO_PCF0, AFIO_PCF0_I2C0_REMAP);
    EXPECT_EQ(RCU_APB2EN, RCU_APB2EN_AFEN);
    AFIO_PCF0 = 0;
    I2C_CTL0(I2C0) = I2C_CTL0_I2CEN;
    EXPECT_EQ(prepare_bus(&owner, pclk, 100000U), NX_ERROR_BUSY);
    EXPECT_EQ(I2C_CTL0(I2C0), I2C_CTL0_I2CEN);
    EXPECT_EQ(wire.resets, 0U);
    EXPECT_EQ(owner.pclk_hz, 0U);
    EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_I2C0EN, 0U);
}
TEST_F(Gd32I2c, LockedPinsDelayReleaseWithoutChangingLatchesOrBorrowedGate) {
    RCU_APB2EN = RCU_APB2EN_PBEN;
    GPIO_CTL0(GPIOB) = 0x48123456;
    GPIOx_SPD(GPIOB) = 0x41;
    GPIO_OCTL(GPIOB) = GPIO_PIN_7;
    ASSERT_NO_FATAL_FAILURE(prepare());
#if defined(NX_GD32_SMBUS_HOST)
    EXPECT_EQ(GPIO_CTL0(GPIOB), 0xeee23456U);
#else
    EXPECT_EQ(GPIO_CTL0(GPIOB), 0xee123456U);
#endif
    GPIO_LOCK(GPIOB) = GPIO_LOCK_LKK | GPIO_PIN_6;
    EXPECT_EQ(nx_gd403_i2c_close(&owner), NX_ERROR_BUSY);
    EXPECT_TRUE(owner.pins_owned);
    EXPECT_NE(RCU_APB1EN & RCU_APB1EN_I2C0EN, 0U);
    GPIO_LOCK(GPIOB) = 0;
    ASSERT_EQ(nx_gd403_i2c_close(&owner), NX_SUCCESS);
    EXPECT_EQ(GPIOx_SPD(GPIOB), 0x41U);
    EXPECT_EQ(GPIO_OCTL(GPIOB), GPIO_PIN_7);
    EXPECT_EQ(GPIO_CTL0(GPIOB), 0x48123456U);
    EXPECT_EQ(RCU_APB2EN, RCU_APB2EN_PBEN);
    EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_I2C0EN, 0U);
}
TEST_F(Gd32I2c, RemappedLiveRouteFailsBeforeStartOrBufferBorrow) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    AFIO_PCF0 = AFIO_PCF0_I2C0_REMAP;
    nx_i2c_message_t msg = nx_i2c_message_read(output, 2);
    EXPECT_EQ(transfer(&msg, 1), NX_ERROR_IO);
    EXPECT_EQ(count, 99U);
    EXPECT_TRUE(wire.start_poap.empty());
    EXPECT_EQ(nx_i2c_port_recover(&bus), NX_ERROR_IO);
    EXPECT_EQ(AFIO_PCF0, AFIO_PCF0_I2C0_REMAP);
    AFIO_PCF0 = 0;
    ASSERT_EQ(nx_i2c_port_recover(&bus), NX_SUCCESS);
    EXPECT_EQ(transfer(&msg, 1), NX_SUCCESS);
}
#else
TEST_F(Gd32I2c, ReceiptDefersLockedPinRestoreAndPreservesForeignClockAndPads) {
    GPIO_CTL(GPIOB) = 0xeeeeeeee;
    GPIO_AFSEL0(GPIOB) = 0x12345678;
    RCU_APB1EN = RCU_APB1EN_I2C0EN;
    EXPECT_EQ(prepare_bus(&owner, pclk, 100000), NX_ERROR_BUSY);
    RCU_APB1EN = 0;
    ASSERT_NO_FATAL_FAILURE(prepare());
    EXPECT_TRUE(nx_gd32_i2c_route_ready());
    GPIO_LOCK(GPIOB) = GPIO_LOCK_LKK | GPIO_PIN_7;
    EXPECT_EQ(nx_gd32_i2c_close(&owner), NX_ERROR_BUSY);
    EXPECT_TRUE(owner.pins_owned);
    GPIO_LOCK(GPIOB) = 0;
    EXPECT_EQ(nx_gd32_i2c_close(&owner), NX_SUCCESS);
    EXPECT_FALSE(owner.pins_owned);
    EXPECT_EQ(GPIO_CTL(GPIOB), 0xeeeeeeeeU);
    EXPECT_EQ(GPIO_AFSEL0(GPIOB), 0x12345678U);
    EXPECT_EQ(RCU_AHB1EN, RCU_AHB1EN_PBEN);
    EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_I2C0EN, 0U);
}
#endif

TEST_F(Gd32I2c, PB5IsOwnedOnlyByTheThreePinHost) {
    GPIO_LOCK(GPIOB) = GPIO_LOCK_LKK | GPIO_PIN_5;
#if defined(NX_GD32_SMBUS_HOST)
    EXPECT_EQ(prepare_bus(&owner, pclk, 100000), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_I2C0EN, 0U);
#if defined(GD32F403)
    EXPECT_EQ(RCU_APB2EN, 0U);
#endif
#elif defined(GD32F403)
    GPIO_CTL0(GPIOB) = 0x00d00000U;
    ASSERT_NO_FATAL_FAILURE(prepare());
    EXPECT_EQ(GPIO_CTL0(GPIOB) & 0x00f00000U, 0x00d00000U);
    EXPECT_EQ(nx_gd403_i2c_close(&owner), NX_SUCCESS);
#else
    GPIO_AFSEL0(GPIOB) = 0x00d00000U;
    ASSERT_NO_FATAL_FAILURE(prepare());
    EXPECT_EQ(GPIO_AFSEL0(GPIOB) & 0x00f00000U, 0x00d00000U);
    EXPECT_EQ(nx_gd32_i2c_close(&owner), NX_SUCCESS);
#endif
}
#if defined(NX_GD32_SMBUS_HOST)
#if defined(GD32F403)
TEST_F(Gd32I2c, DormantSecondAddressPreventsHostResetAndReturnsBorrowedGates) {
    RCU_APB2EN = RCU_APB2EN_AFEN;
    GPIO_CTL0(GPIOB) = 0xab123456U;
    constexpr uint32_t secondary = (0x55U << 1U) | I2C_SADDR1_DUADEN;
    I2C_SADDR1(I2C0) = secondary;
    EXPECT_EQ(prepare_bus(&owner, pclk, 100000U), NX_ERROR_BUSY);
    EXPECT_EQ(I2C_SADDR1(I2C0), secondary);
    EXPECT_EQ(wire.resets, 0U);
    EXPECT_EQ(RCU_APB2EN, RCU_APB2EN_AFEN);
    EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_I2C0EN, 0U);
    EXPECT_EQ(GPIO_CTL0(GPIOB), 0xab123456U);
    EXPECT_EQ(owner.pclk_hz, 0U);
}
#endif
TEST_F(Gd32I2c, WirePecCoversBothAddressesAndBadTailNeverAuthenticatesPayload) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    ASSERT_EQ(I2C_CTL0(I2C0),
              I2C_CTL0_I2CEN | I2C_CTL0_SMBEN | I2C_CTL0_SMBSEL);
    nx_smbus_binding_t link{&device, &bus, peer};
    nx_smbus_pec_state_t status = NX_SMBUS_PEC_NOT_CHECKED;
    uint8_t command = 0x32U;
#if defined(GD32F403)
    constexpr uint8_t write_crc = 0x39, read_crc = 0xa4;
#else
    constexpr uint8_t write_crc = 0x61, read_crc = 0x80;
#endif
    wire.reply = {0x12, 0x34, read_crc};
    ASSERT_EQ(nx_smbus_transaction(&link, {&command, 1, nullptr},
                                   {output, 2, 3}, 200, &status),
              NX_SUCCESS);
    EXPECT_EQ(status, NX_SMBUS_PEC_VALID);
    EXPECT_EQ(wire.addresses,
              (std::vector<uint32_t>{peer * 2U, peer * 2U + 1U}));
    EXPECT_EQ(wire.bytes, (std::vector<uint32_t>{0x32}));
    EXPECT_EQ(output[0], 0x12);
    EXPECT_EQ(output[1], 0x34);
    EXPECT_EQ(wire.stops, 1U);
    EXPECT_EQ(wire.released, 1U);
    wire.reply[2] ^= 1;
    wire.reads = 0;
    EXPECT_EQ(nx_smbus_transaction(&link, {&command, 1, nullptr},
                                   {output, 2, 3}, 300, &status),
              NX_ERROR_IO);
    EXPECT_EQ(status, NX_SMBUS_PEC_ERROR);
    EXPECT_FALSE(owner.fault);
    uint8_t write[] = {0x32, 0x12, 0x34, 0};
    ASSERT_EQ(
        nx_smbus_transaction(&link, {write, 3, &write[3]}, {}, 400, &status),
        NX_SUCCESS);
    EXPECT_EQ(write[3], write_crc);
    EXPECT_EQ(wire.bytes.back(), write_crc);
    EXPECT_EQ(status, NX_SMBUS_PEC_NOT_CHECKED);
    EXPECT_EQ(close_bus(&owner), NX_SUCCESS);
}
TEST_F(Gd32I2c, HeldAlertAllowsHostQueriesAndW0cPreservesANewTimeout) {
#if defined(GD32F403)
    GPIO_CTL0(GPIOB) = 0x00b00000;
#else
    GPIO_PUD(GPIOB) = 0x400;
    GPIO_AFSEL0(GPIOB) = 0x00b00000;
#endif
    ASSERT_NO_FATAL_FAILURE(prepare());
#if defined(GD32F403)
    EXPECT_EQ(GPIO_CTL0(GPIOB) & 0xfff00000U, 0xeee00000U);
#else
    EXPECT_EQ(GPIO_AFSEL0(GPIOB) & 0xfff00000U, 0x44400000U);
#endif
    EXPECT_EQ(I2C_CTL1(I2C0), pclk / 1000000U);
    bool alert = false;
    I2C_STAT0(I2C0) = I2C_STAT0_SMBALT;
    ASSERT_EQ(nx_gd32_smbus_alert(&bus, &alert), NX_SUCCESS);
    EXPECT_TRUE(alert);
    EXPECT_NE(I2C_STAT0(I2C0) & I2C_STAT0_SMBALT, 0U);
    nx_gd32_i2c_endpoint_t ara_child{&owner, 0x0c, 7};
    nx_i2c_endpoint_t ara{&nx_gd32_i2c_endpoint_ops, &ara_child};
    nx_i2c_message_t query = nx_i2c_message_read(output, 1);
    ASSERT_EQ(nx_i2c_endpoint_transaction(&ara, &query, 1, 200, &count),
              NX_SUCCESS);
    EXPECT_EQ(wire.addresses.back(), 0x19U);
    GPIO_ISTAT(GPIOB) |= GPIO_PIN_5;
    wire.alert_events = I2C_STAT0_SMBALT | I2C_STAT0_PECERR;
    wire.late_errors = I2C_STAT0_SMBTO;
    I2C_STAT0(I2C0) = wire.alert_events;
    ASSERT_EQ(nx_gd32_smbus_alert(&bus, &alert), NX_SUCCESS);
    EXPECT_TRUE(alert);
    EXPECT_EQ(I2C_STAT0(I2C0), I2C_STAT0_SMBTO | I2C_STAT0_PECERR);
    ASSERT_EQ(nx_gd32_smbus_alert(&bus, &alert), NX_SUCCESS);
    EXPECT_FALSE(alert);
    ASSERT_EQ(close_bus(&owner), NX_SUCCESS);
#if defined(GD32F403)
    EXPECT_EQ(GPIO_CTL0(GPIOB), 0x00b00000U);
#else
    EXPECT_EQ(GPIO_PUD(GPIOB), 0x400U);
    EXPECT_EQ(GPIO_AFSEL0(GPIOB), 0x00b00000U);
#endif
}
TEST_F(Gd32I2c,
       AlertSamplingRequiresALiveDomainThroughTheLastReadAndAcknowledge) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    bool alert = false;
    wire.gate_after_sample = true;
    EXPECT_EQ(nx_gd32_smbus_alert(&bus, &alert), NX_ERROR_STATE);
    EXPECT_FALSE(alert);
    RCU_APB1EN |= RCU_APB1EN_I2C0EN;
    wire.gate_after_sample = false;
    GPIO_ISTAT(GPIOB) |= GPIO_PIN_5;
    I2C_STAT0(I2C0) = wire.alert_events = I2C_STAT0_SMBALT;
    wire.reset_after_clear = true;
    EXPECT_EQ(nx_gd32_smbus_alert(&bus, &alert), NX_ERROR_STATE);
    EXPECT_FALSE(alert);
    RCU_APB1RST &= ~static_cast<uint32_t>(RCU_APB1RST_I2C0RST);
    wire.reset_after_clear = false;
    I2C_STAT0(I2C0) = wire.alert_events = I2C_STAT0_SMBALT;
    wire.relatch = true;
    EXPECT_EQ(nx_gd32_smbus_alert(&bus, &alert), NX_ERROR_BUSY);
    EXPECT_FALSE(alert);
    wire.relatch = false;
    wire.alert_events = I2C_STAT0_SMBALT;
    EXPECT_EQ(nx_gd32_smbus_alert(&bus, &alert), NX_SUCCESS);
    EXPECT_TRUE(alert);
    EXPECT_EQ(close_bus(&owner), NX_SUCCESS);
}
TEST_F(Gd32I2c, LostPeripheralClockBeforeDataKeepsTheGateReceiptForRecovery) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_smbus_binding_t link{&device, &bus, peer};
    uint8_t w[2] = {1, 0};
    nx_smbus_pec_state_t status = NX_SMBUS_PEC_VALID;
    unsigned resets = wire.resets;
    wire.lose_gate_after_address = true;
    EXPECT_EQ(nx_smbus_transaction(&link, {w, 1, w + 1}, {}, 200, &status),
              NX_ERROR_IO);
    EXPECT_EQ(status, NX_SMBUS_PEC_NOT_CHECKED);
    EXPECT_TRUE(wire.bytes.empty());
    EXPECT_EQ(wire.resets, resets);
    EXPECT_TRUE(owner.fault);
    EXPECT_NE(close_bus(&owner), NX_SUCCESS);
    RCU_APB1EN |= RCU_APB1EN_I2C0EN;
    wire.lose_gate_after_address = false;
    ASSERT_EQ(close_bus(&owner), NX_SUCCESS);
}
TEST_F(Gd32I2c,
       HardwareClockTimeoutWithdrawsOnceAndBeforeRetryChecksRoleAndBus) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_smbus_binding_t link{&device, &bus, peer};
    uint8_t w[2] = {1, 0};
    nx_smbus_pec_state_t status = NX_SMBUS_PEC_VALID;
    wire.hold_clock = true;
    unsigned initial = wire.resets;
    EXPECT_EQ(nx_smbus_transaction(&link, {w, 1, w + 1}, {}, 200, &status),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(status, NX_SMBUS_PEC_NOT_CHECKED);
    EXPECT_EQ(wire.stops, 0U);
    EXPECT_TRUE(owner.fault);
    EXPECT_GT(wire.resets, initial);
    wire.hold_clock = false;
    GPIO_ISTAT(GPIOB) &= ~static_cast<uint32_t>(GPIO_PIN_6);
    EXPECT_EQ(nx_i2c_port_recover(&bus), NX_ERROR_BUSY);
    EXPECT_TRUE(owner.fault);
    GPIO_ISTAT(GPIOB) |= GPIO_PIN_6;
    ASSERT_EQ(nx_i2c_port_recover(&bus), NX_SUCCESS);
    ASSERT_EQ(nx_smbus_transaction(&link, {w, 1, w + 1}, {}, 300, &status),
              NX_SUCCESS);
    I2C_SADDR1(I2C0) = I2C_SADDR1_DUADEN;
    auto starts = wire.start_poap.size();
    EXPECT_EQ(nx_smbus_transaction(&link, {w, 1, w + 1}, {}, 400, &status),
              NX_ERROR_IO);
    EXPECT_EQ(wire.start_poap.size(), starts);
    ASSERT_EQ(nx_i2c_port_recover(&bus), NX_SUCCESS);
    ASSERT_EQ(close_bus(&owner), NX_SUCCESS);
}
#endif
