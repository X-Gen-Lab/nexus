/**
 * \file            spi_test.cpp
 * \brief           GD32F470 polling SPI tests with modeled registers
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/spi/instance.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "nexus/arch/arch.h"
}
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
struct Model {
    uint64_t now;
    bool masked, stuck_rx, stuck_cs, bad_reset, overrun, stuck_drain;
    unsigned assertions, withdrawals, sent, resets;
    std::array<uint8_t, 8> bytes;
    uint32_t control;
};
Model model;
class Gd32Spi : public testing::Test {
  protected:
    nx_gd32_spi_config_t config{SPI0, GPIOA, 16000000U, 5, 6, 7, 4};
    nx_gd32_spi_t owner{};
    nx_gd32_spi_endpoint_t child{&owner, GPIOA, 1000000U, 4, 0, false};
    nx_spi_port_t bus{&nx_gd32_spi_ops, &owner};
    nx_spi_endpoint_t device{&nx_gd32_spi_endpoint_ops, &child};
    size_t count{99};
    uint8_t data[3]{0x00, 0x5a, 0xff};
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
        model = {};
        RCU_AHB1EN = RCU_AHB1EN_PAEN;
    }
    void TearDown() override {
        if (peripheral != MAP_FAILED) {
            EXPECT_EQ(munmap(peripheral, 0x30000), 0);
        }
        if (cortex != MAP_FAILED) {
            EXPECT_EQ(munmap(cortex, 0x1000), 0);
        }
    }
    nx_result_t exchange(const uint8_t* tx, uint8_t* rx, size_t n = 3U,
                         uint64_t limit = 100U) {
        return nx_spi_endpoint_transfer(&device, tx, rx, n, limit, &count);
    }
    void prepare() {
        ASSERT_EQ(nx_gd32_spi_prepare(&owner, &config), NX_SUCCESS);
    }
};
} /* namespace */
/** \brief Side effects of GPIO BOP occur on the peripheral bus, before
 * readback. */
extern "C" void nx_arch_dsb(void) {
    uint32_t old = GPIO_OCTL(GPIOA);
    uint32_t bop = GPIO_BOP(GPIOA);
    if (!model.stuck_cs || (bop & GPIO_PIN_4) == 0U)
        GPIO_OCTL(GPIOA) = (old | (bop & 0xffffU)) & ~(bop >> 16U);
    GPIO_BOP(GPIOA) = 0;
    if (((old ^ GPIO_OCTL(GPIOA)) & GPIO_PIN_4) != 0U) {
        if ((old & GPIO_PIN_4) != 0U)
            ++model.assertions;
        else
            ++model.withdrawals;
    }
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return model.masked;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return ++model.now;
}
extern "C" void __real_spi_i2s_deinit(uint32_t);
extern "C" void __real_spi_i2s_data_transmit(uint32_t, uint16_t);
extern "C" uint16_t __real_spi_i2s_data_receive(uint32_t);
extern "C" void __wrap_spi_i2s_deinit(uint32_t base) {
    __real_spi_i2s_deinit(base);
    ++model.resets;
    if (!model.bad_reset) {
        SPI_CTL0(base) = 0U;
        SPI_CTL1(base) = 0U;
        SPI_STAT(base) = SPI_STAT_TBE;
    }
}
extern "C" void __wrap_spi_i2s_data_transmit(uint32_t base, uint16_t value) {
    EXPECT_EQ(GPIO_OCTL(GPIOA) & GPIO_PIN_4, 0U);
    model.control = SPI_CTL0(base);
    __real_spi_i2s_data_transmit(base, value);
    EXPECT_LT(model.sent, model.bytes.size());
    if (model.sent < model.bytes.size())
        model.bytes[model.sent] = static_cast<uint8_t>(SPI_DATA(base));
    ++model.sent;
    SPI_DATA(base) = value ^ 0xa5U;
    SPI_STAT(base) = SPI_STAT_TBE |
                     (model.stuck_rx ? SPI_STAT_TRANS : SPI_STAT_RBNE) |
                     (model.overrun ? SPI_STAT_RXORERR : 0U);
}
extern "C" uint16_t __wrap_spi_i2s_data_receive(uint32_t base) {
    const auto value = __real_spi_i2s_data_receive(base);
    SPI_STAT(base) = SPI_STAT_TBE | (model.stuck_drain ? SPI_STAT_TRANS : 0U);
    return value;
}

TEST_F(Gd32Spi, Spi0ModeRateInPlaceBytesAndOneCompleteCsInterval) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    child.mode = 3;
    child.lsb_first = true;
    ASSERT_TRUE(nx_spi_endpoint_on_port(&device, &bus));
    ASSERT_EQ(exchange(data, data), NX_SUCCESS);
    EXPECT_EQ(count, 3U);
    EXPECT_EQ(model.bytes[0], 0);
    EXPECT_EQ(model.bytes[2], 0xff);
    EXPECT_EQ(data[0], 0xa5);
    EXPECT_EQ(data[1], 0xff);
    EXPECT_EQ(data[2], 0x5a);
    EXPECT_EQ(model.control &
                  (SPI_CTL0_PSC | SPI_CTL0_CKPH | SPI_CTL0_CKPL | SPI_CTL0_LF),
              24U | 3U | SPI_CTL0_LF);
    EXPECT_EQ(model.assertions, 1U);
    EXPECT_EQ(model.withdrawals, 2U);
    EXPECT_EQ(SPI_CTL0(SPI0), 0U);
    EXPECT_EQ(nx_gd32_spi_close(&owner), NX_SUCCESS);
    EXPECT_EQ(RCU_APB2EN & RCU_APB2EN_SPI0EN, 0U);
    EXPECT_NE(RCU_AHB1EN & RCU_AHB1EN_PAEN, 0U);
}
TEST_F(Gd32Spi, NullDirectionsUseDummyOrDiscard) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    ASSERT_EQ(exchange(nullptr, data, 1), NX_SUCCESS);
    EXPECT_EQ(data[0], 0x5a);
    EXPECT_EQ(model.bytes[0], 0xff);
    EXPECT_EQ(exchange(data, nullptr, 1), NX_SUCCESS);
    EXPECT_EQ(count, 1U);
}
TEST_F(Gd32Spi, IncomingOwnerDeadlineBusyAndAliasingDoNotMutate) {
    RCU_APB2EN = RCU_APB2EN_SPI0EN;
    EXPECT_EQ(nx_gd32_spi_prepare(&owner, &config), NX_ERROR_BUSY);
    RCU_APB2EN = 0;
    ASSERT_NO_FATAL_FAILURE(prepare());
    EXPECT_EQ(exchange(data, data + 1, 2), NX_ERROR_INVALID);
    EXPECT_EQ(exchange(data, reinterpret_cast<uint8_t*>(&count), 1),
              NX_ERROR_INVALID);
    EXPECT_EQ(exchange(reinterpret_cast<const uint8_t*>(SPI0), data, 1),
              NX_ERROR_INVALID);
    EXPECT_EQ(exchange(data, reinterpret_cast<uint8_t*>(&owner), 1),
              NX_ERROR_INVALID);
    EXPECT_EQ(exchange(data, nullptr, 1, model.now), NX_ERROR_TIMEOUT);
    SPI_STAT(SPI0) = SPI_STAT_TRANS;
    EXPECT_EQ(exchange(data, nullptr, 1), NX_ERROR_BUSY);
    EXPECT_EQ(count, 99U);
    EXPECT_EQ(model.sent, 0U);
    EXPECT_EQ(model.assertions, 0U);
}
TEST_F(Gd32Spi,
       TimeoutResetsWithoutRetainingPayloadAndExplicitRecoverAllowsRetry) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    model.stuck_rx = true;
    EXPECT_EQ(exchange(data, data, 1, model.now + 6), NX_ERROR_TIMEOUT);
    EXPECT_EQ(count, 0U);
    EXPECT_NE(GPIO_OCTL(GPIOA) & GPIO_PIN_4, 0U);
    EXPECT_EQ(exchange(data, data, 1), NX_ERROR_STATE);
    model.stuck_rx = false;
    EXPECT_EQ(nx_spi_port_recover(&bus), NX_SUCCESS);
    EXPECT_EQ(exchange(data, data, 1), NX_SUCCESS);
    EXPECT_EQ(count, 1U);
}
TEST_F(Gd32Spi, ErrorAndUnprovenCsWithdrawalRetainRecoveryOwnership) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    model.stuck_cs = true;
    model.overrun = true;
    EXPECT_EQ(exchange(data, data, 1), NX_ERROR_IO);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(data[0], 0U);
    EXPECT_EQ(nx_spi_port_recover(&bus), NX_ERROR_IO);
    EXPECT_TRUE(owner.fault);
    EXPECT_EQ(nx_gd32_spi_close(&owner), NX_ERROR_IO);
    EXPECT_NE(owner.config, nullptr);
    model.stuck_cs = false;
    EXPECT_EQ(nx_gd32_spi_close(&owner), NX_SUCCESS);
}
TEST_F(Gd32Spi, ColdLockRejectsAndCloseRestoresOnlyOwnedPins) {
    GPIO_LOCK(GPIOA) = GPIO_LOCK_LKK | GPIO_PIN_6;
    EXPECT_EQ(nx_gd32_spi_prepare(&owner, &config), NX_ERROR_BUSY);
    GPIO_LOCK(GPIOA) = 0;
    GPIO_CTL(GPIOA) = 0xabbc4555U;
    GPIO_OSPD(GPIOA) = 0x12345678U;
    GPIO_AFSEL0(GPIOA) = 0x11111111U;
    GPIO_OCTL(GPIOA) = GPIO_PIN_0;
    ASSERT_NO_FATAL_FAILURE(prepare());
    GPIO_CTL(GPIOA) ^= 2U;
    GPIO_AFSEL0(GPIOA) ^= 9U;
    EXPECT_EQ(nx_gd32_spi_close(&owner), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA), 0xabbc4557U);
    EXPECT_EQ(GPIO_AFSEL0(GPIOA), 0x11111118U);
    EXPECT_EQ(GPIO_OSPD(GPIOA), 0x12345678U);
    EXPECT_EQ(GPIO_OCTL(GPIOA), static_cast<uint32_t>(GPIO_PIN_0));
}

TEST_F(Gd32Spi, LastByteDoesNotProveWireIdleOrPermitUnverifiedAbort) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    model.stuck_drain = true;
    model.bad_reset = true;
    EXPECT_EQ(exchange(data, data, 1, model.now + 10), NX_ERROR_IO);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & GPIO_PIN_4, 0U);
    EXPECT_EQ(nx_spi_port_recover(&bus), NX_ERROR_IO);
    model.bad_reset = false;
    EXPECT_EQ(nx_spi_port_recover(&bus), NX_SUCCESS);
    EXPECT_NE(GPIO_OCTL(GPIOA) & GPIO_PIN_4, 0U);
    EXPECT_EQ(model.sent, 1U);
}

TEST_F(Gd32Spi, ChangedPinMuxAndLostGatesDoNotStartANewTransaction) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    GPIO_CTL(GPIOA) &= ~UINT32_C(0x300);
    EXPECT_EQ(exchange(data, nullptr, 1), NX_ERROR_IO);
    EXPECT_EQ(count, 99U);
    EXPECT_EQ(model.assertions, 0U);
    EXPECT_EQ(nx_spi_port_recover(&bus), NX_ERROR_IO);
    GPIO_CTL(GPIOA) |= UINT32_C(0x100);
    EXPECT_EQ(nx_spi_port_recover(&bus), NX_SUCCESS);
    RCU_APB2EN = 0;
    EXPECT_EQ(exchange(data, nullptr, 1), NX_ERROR_IO);
    EXPECT_EQ(count, 99U);
    EXPECT_EQ(nx_gd32_spi_close(&owner), NX_ERROR_IO);
    EXPECT_NE(owner.config, nullptr);
    RCU_APB2EN = RCU_APB2EN_SPI0EN;
    EXPECT_EQ(nx_gd32_spi_close(&owner), NX_SUCCESS);
}
