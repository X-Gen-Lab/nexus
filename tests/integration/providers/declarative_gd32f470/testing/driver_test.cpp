/**
 * \file            driver_test.cpp
 * \brief           Actual GD32 SPL paths under explicit MMIO observations
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-14
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f4xx_provider.h"
#include "nexus/arch/arch.h"
}
#include "nexus/io/uart_wire.h"
#include <gtest/gtest.h>
#include <new>
#include <sys/mman.h>

namespace {
uint64_t now;
uint32_t masks;
bool irq_enabled;
uint32_t irq_priority;
bool gpio_mode_fault, drop_uart_baud, watch_gpio_detach, drop_gpio_type;
unsigned gpio_type_writes;
bool drop_gpio_bias;
uint32_t gpio_mode_value;
class Gd32Reference : public testing::Test {
  protected:
    nx_gd32_gpio_state_t gpio{};
    nx_gd32_uart_state_t uart{};
    nx_uart_rx_event_t events[2]{};
    nx_gd32_gpio_config_t gpio_config{GPIOA, GPIO_PIN_4, GPIO_PIN_4,
                                      GPIO_OTYPE_PP};
    nx_gd32_uart_config_t uart_config{USART0, 115200U, events, 2U, 5U, 0U};
    nx_gpio_port_t gpio_face{&nx_gd32_gpio_ops, &gpio};
    nx_uart_port_t uart_face{&nx_gd32_uart_ops, &uart};
    void* peripherals{MAP_FAILED};
    void* cortex{MAP_FAILED};
    void SetUp() override {
        peripherals =
            mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                 PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_NE(peripherals, MAP_FAILED);
        cortex = mmap(reinterpret_cast<void*>(SCS_BASE), 0x1000U,
                      PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_NE(cortex, MAP_FAILED);
        RCU_CTL = RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB;
        RCU_AHB1EN = RCU_AHB1EN_PAEN;
        RCU_APB2EN = RCU_APB2EN_USART0EN;
        USART_STAT0(USART0) = USART_STAT0_TC | USART_STAT0_TBE;
        now = 10U;
        masks = 0U;
        irq_enabled = false;
        irq_priority = 7U;
        gpio_mode_fault = false;
        drop_uart_baud = watch_gpio_detach = drop_gpio_type = false;
        gpio_type_writes = 0U;
        drop_gpio_bias = false;
        gpio_mode_value = 0U;
    }
    void TearDown() override {
        if (peripherals != MAP_FAILED) {
            EXPECT_EQ(munmap(peripherals, 0x30000U), 0);
        }
        if (cortex != MAP_FAILED) {
            EXPECT_EQ(munmap(cortex, 0x1000U), 0);
        }
    }
    void start_uart() {
        ASSERT_EQ(nx_gd32_uart_prepare(&uart, &uart_config), NX_SUCCESS);
    }
    void irq(uint32_t status) {
        USART_STAT0(USART0) = status;
        nx_gd32_uart_irq(&uart);
    }
};
} /* namespace */

TEST_F(Gd32Reference,
       InputSamplingPreservesLatchAndRestoresOnlySelectedFields) {
    nx_gd32_gpio_input_t input{};
    const nx_gd32_gpio_input_config_t config{GPIOA, GPIO_PIN_4,
                                             GPIO_PUPD_PULLDOWN};
    nx_gpio_port_t face{&nx_gd32_gpio_input_ops, &input};
    GPIO_CTL(GPIOA) = 0x55555555U;
    GPIO_PUD(GPIOA) = 0x11111111U;
    GPIO_OCTL(GPIOA) = GPIO_PIN_4;
    ASSERT_EQ(nx_gd32_gpio_input_prepare(&input, &config), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA), 0x55555455U);
    EXPECT_EQ(GPIO_PUD(GPIOA), 0x11111211U);
    uint32_t level = 0U;
    GPIO_ISTAT(GPIOA) = GPIO_PIN_4 | GPIO_PIN_5;
    EXPECT_EQ(nx_gpio_port_read(&face, &level), NX_SUCCESS);
    EXPECT_EQ(level, static_cast<uint32_t>(GPIO_PIN_4));
    EXPECT_EQ(nx_gpio_port_write(&face, 0U, GPIO_PIN_4), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_gpio_port_toggle(&face, GPIO_PIN_4), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(GPIO_OCTL(GPIOA), static_cast<uint32_t>(GPIO_PIN_4));
    GPIO_LOCK(GPIOA) = GPIO_LOCK_LKK | GPIO_PIN_4;
    EXPECT_EQ(nx_gd32_gpio_input_close(&input), NX_ERROR_BUSY);
    EXPECT_EQ(input.config, &config);
    GPIO_LOCK(GPIOA) = 0U;
    GPIO_CTL(GPIOA) ^= 3U;
    ASSERT_EQ(nx_gd32_gpio_input_close(&input), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA), 0x55555556U);
    EXPECT_EQ(GPIO_PUD(GPIOA), 0x11111111U);
    EXPECT_EQ(nx_gpio_port_read(&face, &level), NX_ERROR_STATE);
}

TEST_F(Gd32Reference, GpioMasksInputAndCombinesAtomicSetReset) {
    ASSERT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_SUCCESS);
    GPIO_ISTAT(GPIOA) = GPIO_PIN_4 | GPIO_PIN_5;
    uint32_t value = 0U;
    EXPECT_EQ(nx_gpio_port_read(&gpio_face, &value), NX_SUCCESS);
    EXPECT_EQ(value, static_cast<uint32_t>(GPIO_PIN_4));
    EXPECT_EQ(nx_gpio_port_write(&gpio_face, 0U, GPIO_PIN_4), NX_SUCCESS);
    EXPECT_EQ(GPIO_BOP(GPIOA), static_cast<uint32_t>(GPIO_PIN_4 << 16U));
    const auto before = GPIO_BOP(GPIOA);
    EXPECT_EQ(nx_gpio_port_write(&gpio_face, GPIO_PIN_5, 0U),
              NX_ERROR_PERMISSION);
    EXPECT_EQ(GPIO_BOP(GPIOA), before);
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
}

TEST_F(Gd32Reference, DefaultOutputBindingPreservesSelectedSlew) {
    GPIO_OSPD(GPIOA) = 2U << 8U;
    ASSERT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_SUCCESS);
    EXPECT_EQ(GPIO_OSPD(GPIOA) & (3U << 8U), 2U << 8U);
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
}

TEST_F(Gd32Reference, InvalidPinOwnershipRejectsBeforeMutation) {
    gpio_config.mask = 0U;
    const auto before = GPIO_CTL(GPIOA);
    EXPECT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_ERROR_INVALID);
    EXPECT_EQ(GPIO_CTL(GPIOA), before);
    EXPECT_EQ(gpio.config, nullptr);
}

TEST_F(Gd32Reference, GpioInstancesDoNotShareMutableState) {
    ASSERT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_SUCCESS);
    RCU_AHB1EN |= RCU_AHB1EN_PBEN;
    nx_gd32_gpio_state_t second{};
    nx_gd32_gpio_config_t config{GPIOB, GPIO_PIN_1, 0U, GPIO_OTYPE_PP};
    ASSERT_EQ(nx_gd32_gpio_prepare(&second, &config), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
    nx_gpio_port_t face{&nx_gd32_gpio_ops, &second};
    EXPECT_EQ(nx_gpio_port_write(&face, GPIO_PIN_1, 0U), NX_SUCCESS);
    EXPECT_EQ(GPIO_BOP(GPIOB), static_cast<uint32_t>(GPIO_PIN_1));
    EXPECT_EQ(nx_gd32_gpio_close(&second), NX_SUCCESS);
}

#ifdef NX_GD32_USART0_LIN
TEST_F(Gd32Reference, LinBreakRetainsDescriptorUntilCommandAndWireComplete) {
    uart_config.baud = 19200U;
    uart_config.lin_break_bits = 11U;
    ASSERT_NO_FATAL_FAILURE(start_uart());
    EXPECT_EQ(USART_CTL1(USART0),
              USART_CTL1_LMEN | USART_CTL1_LBDIE | USART_CTL1_LBLEN);
    nx_uart_tx_request_t tx{};
    nx_request_initialize(&tx.base);
    ASSERT_EQ(nx_uart_lin_break_prepare(&tx, 100U), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &tx), NX_SUCCESS);
    EXPECT_NE(USART_CTL0(USART0) & USART_CTL0_SBKCMD, 0U);
    irq(USART_STAT0_TC);
    nx_uart_port_service(&uart_face);
    EXPECT_EQ(nx_request_state(&tx.base), NX_REQUEST_ACTIVE);
    USART_CTL0(USART0) &= ~USART_CTL0_SBKCMD;
    irq(USART_STAT0_TC);
    nx_uart_port_service(&uart_face);
    nx_result_t result{};
    size_t count = 1U;
    ASSERT_EQ(nx_request_result(&tx.base, &result, &count), NX_SUCCESS);
    EXPECT_EQ(result, NX_SUCCESS);
    EXPECT_EQ(count, 0U);
}
TEST_F(Gd32Reference, LinRejectsStaleBreakAndCarriesCancellationToWireIdle) {
    uart_config.lin_break_bits = 10U;
    uart_config.baud = 19200U;
    USART_STAT0(USART0) = USART_STAT0_LBDF;
    ASSERT_EQ(nx_gd32_uart_prepare(&uart, &uart_config), NX_ERROR_BUSY);
    EXPECT_EQ(uart.config, nullptr);
    EXPECT_EQ(USART_BAUD(USART0), 0U);
    USART_STAT0(USART0) = USART_STAT0_TC | USART_STAT0_TBE;
    ASSERT_NO_FATAL_FAILURE(start_uart());
    nx_uart_tx_request_t tx{};
    nx_request_initialize(&tx.base);
    ASSERT_EQ(nx_uart_lin_break_prepare(&tx, 100U), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &tx), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_cancel(&uart_face, &tx), NX_SUCCESS);
    irq(USART_STAT0_TC);
    nx_uart_port_service(&uart_face);
    EXPECT_EQ(nx_request_state(&tx.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(nx_gd32_uart_close(&uart), NX_ERROR_BUSY);
    USART_CTL0(USART0) &= ~USART_CTL0_SBKCMD;
    irq(USART_STAT0_TC);
    nx_uart_port_service(&uart_face);
    nx_result_t result{};
    size_t count{};
    ASSERT_EQ(nx_request_result(&tx.base, &result, &count), NX_SUCCESS);
    EXPECT_EQ(result, NX_ERROR_CANCELLED);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(nx_gd32_uart_close(&uart), NX_SUCCESS);
}
TEST_F(Gd32Reference, LinBreakPublishesOneStatusFactAndWithdrawsItsSource) {
    uart_config.baud = 9600U;
    uart_config.lin_break_bits = 10U;
    ASSERT_NO_FATAL_FAILURE(start_uart());
    irq(USART_STAT0_LBDF);
    nx_uart_rx_event_t event{};
    size_t count{};
    ASSERT_EQ(nx_uart_port_read_events(&uart_face, &event, 1U, &count),
              NX_SUCCESS);
    ASSERT_EQ(count, 1U);
    EXPECT_EQ(event.flags, NX_UART_EVENT_BREAK | NX_UART_EVENT_NO_BYTE);
    EXPECT_EQ(USART_STAT0(USART0) & USART_STAT0_LBDF, 0U);
    ASSERT_EQ(nx_gd32_uart_close(&uart), NX_SUCCESS);
    EXPECT_EQ(USART_CTL1(USART0) & USART_CTL1_LBDIE, 0U);
}
#endif

TEST_F(Gd32Reference, ForeignProtocolStateRefusesTakeoverBeforeClockedWrites) {
    const struct {
        volatile uint32_t* reg;
        uint32_t value;
    } foreign[] = {{&USART_CTL3(USART0), USART_CTL3_RTEN},
                   {&USART_RT(USART0), 16U},
                   {&USART_GP(USART0), 1U},
                   {&USART_STAT1(USART0), USART_STAT1_RTF},
                   {&USART_CHC(USART0), USART_CHC_BCM}};
    for (const auto& setting : foreign) {
        *setting.reg = setting.value;
        ASSERT_EQ(nx_gd32_uart_prepare(&uart, &uart_config), NX_ERROR_BUSY);
        EXPECT_EQ(*setting.reg, setting.value);
        EXPECT_EQ(USART_CTL0(USART0), 0U);
        EXPECT_EQ(USART_BAUD(USART0), 0U);
        EXPECT_EQ(uart.config, nullptr);
        EXPECT_FALSE(irq_enabled);
        *setting.reg = 0U;
    }
}

TEST_F(Gd32Reference, RejectsLostBaudBeforeEnablingTheIrq) {
    drop_uart_baud = true;
    EXPECT_EQ(nx_gd32_uart_prepare(&uart, &uart_config), NX_ERROR_IO);
    EXPECT_FALSE(irq_enabled);
    EXPECT_EQ(uart.config, &uart_config);
    drop_uart_baud = false;
    EXPECT_EQ(nx_gd32_uart_close(&uart), NX_SUCCESS);
}

TEST_F(Gd32Reference, UartBorrowsUntilObservedWireCompletionAndService) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    uint8_t byte = 0x5aU;
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(nx_uart_tx_prepare(&request, &byte, 1U, 100U), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &request), NX_SUCCESS);
    irq(USART_STAT0_TBE | USART_STAT0_TC);
    EXPECT_EQ(USART_DATA(USART0), 0x5aU);
    nx_uart_port_service(&uart_face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    irq(USART_STAT0_TC);
    EXPECT_NE(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    nx_uart_port_service(&uart_face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(uart.active, nullptr);
    nx_result_t result = NX_ERROR_IO;
    size_t count = 0U;
    EXPECT_EQ(nx_request_result(&request.base, &result, &count), NX_SUCCESS);
    EXPECT_EQ(result, NX_SUCCESS);
    EXPECT_EQ(count, 1U);
}

TEST_F(Gd32Reference, CancelRetainsBorrowUntilWireDrainAndStopRefuses) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    uint8_t bytes[]{0x42U, 0x43U};
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(nx_uart_tx_prepare(&request, bytes, sizeof bytes, 100U),
              NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &request), NX_SUCCESS);
    irq(USART_STAT0_TBE);
    EXPECT_EQ(nx_uart_port_cancel(&uart_face, &request), NX_SUCCESS);
    EXPECT_EQ(nx_uart_port_stop(&uart_face), NX_ERROR_BUSY);
    EXPECT_EQ(uart.active, &request);
    irq(USART_STAT0_TBE);
    EXPECT_EQ(USART_DATA(USART0), 0x42U);
    irq(USART_STAT0_TC);
    nx_uart_port_service(&uart_face);
    EXPECT_EQ(request.base.result, NX_ERROR_CANCELLED);
    EXPECT_EQ(nx_uart_port_stop(&uart_face), NX_SUCCESS);
}

TEST_F(Gd32Reference, ExpiredAdmissionHasNoBorrowOrInterruptEffects) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    uint8_t byte = 1U;
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(nx_uart_tx_prepare(&request, &byte, 1U, now), NX_SUCCESS);
    const auto control = USART_CTL0(USART0);
    EXPECT_EQ(nx_uart_port_submit(&uart_face, &request), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(uart.active, nullptr);
    EXPECT_EQ(USART_CTL0(USART0), control);
}

TEST_F(Gd32Reference, ReceiveEventsKeepErrorsAndReportCapacityLoss) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    USART_DATA(USART0) = 0x11U;
    irq(USART_STAT0_RBNE | USART_STAT0_FERR);
    USART_DATA(USART0) = 0x22U;
    irq(USART_STAT0_RBNE);
    USART_DATA(USART0) = 0x33U;
    irq(USART_STAT0_RBNE);
    nx_uart_rx_event_t copied[2]{};
    size_t count = 0U;
    EXPECT_EQ(nx_uart_port_read_events(&uart_face, copied, 2U, &count),
              NX_ERROR_OVERFLOW);
    EXPECT_EQ(count, 2U);
    EXPECT_EQ(copied[0].byte, 0x11U);
    EXPECT_EQ(copied[0].flags, NX_UART_EVENT_FRAMING);
    EXPECT_EQ(copied[1].byte, 0x22U);
}

TEST_F(Gd32Reference, PendingLossBoundaryCannotBeOvertakenByNewBytes) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    for (uint32_t byte : {0x11U, 0x22U, 0x33U}) {
        USART_DATA(USART0) = byte;
        irq(USART_STAT0_RBNE);
    }
    nx_uart_rx_event_t first{};
    size_t count = 0U;
    ASSERT_EQ(nx_uart_port_read_events(&uart_face, &first, 1U, &count),
              NX_ERROR_OVERFLOW);
    USART_DATA(USART0) = 0x44U;
    irq(USART_STAT0_RBNE);
    nx_uart_rx_event_t rest[3]{};
    ASSERT_EQ(nx_uart_port_read_events(&uart_face, rest, 3U, &count),
              NX_ERROR_OVERFLOW);
    ASSERT_EQ(count, 2U);
    EXPECT_EQ(rest[0].byte, 0x22U);
    EXPECT_EQ(rest[1].flags, NX_UART_EVENT_LOSS | NX_UART_EVENT_NO_BYTE);
}

TEST_F(Gd32Reference, ReceiveCountCannotOverwriteLiveControllerMetadata) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    USART_DATA(USART0) = 0x55U;
    irq(USART_STAT0_RBNE);
    nx_uart_rx_event_t result{99U, 99U, 99U};
    EXPECT_EQ(nx_uart_port_read_events(&uart_face, &result, 1U, &uart.tail),
              NX_ERROR_INVALID);
    EXPECT_EQ(result.byte, 99U);
    EXPECT_EQ(uart.queued, 1U);
}

TEST_F(Gd32Reference, TransmitDescriptorCannotOccupyReceiveStorage) {
    alignas(nx_uart_tx_request_t) nx_uart_rx_event_t ring[16]{};
    uart_config.rx_storage = ring;
    uart_config.rx_capacity = 16U;
    ASSERT_NO_FATAL_FAILURE(start_uart());
    auto* request = new (ring) nx_uart_tx_request_t{};
    uint8_t byte = 0x5aU;
    nx_request_initialize(&request->base);
    ASSERT_EQ(nx_uart_tx_prepare(request, &byte, 1U, 100U), NX_SUCCESS);
    const auto control = USART_CTL0(USART0);
    EXPECT_EQ(nx_gd32_uart_validate(&uart, request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_uart_port_submit(&uart_face, request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request->base), NX_REQUEST_READY);
    EXPECT_EQ(uart.active, nullptr);
    EXPECT_EQ(USART_CTL0(USART0), control);
}

TEST_F(Gd32Reference, ReceiveOutputCannotOverwriteBorrowedTransmitDescriptor) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    uint8_t byte = 0x42U;
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(nx_uart_tx_prepare(&request, &byte, 1U, 100U), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &request), NX_SUCCESS);
    USART_DATA(USART0) = 0x55U;
    irq(USART_STAT0_RBNE);
    size_t count = 99U;
    EXPECT_EQ(nx_uart_port_read_bytes(
                  &uart_face, reinterpret_cast<uint8_t*>(&request), 1U, &count),
              NX_ERROR_INVALID);
    EXPECT_EQ(count, 99U);
    EXPECT_EQ(uart.queued, 1U);
}

TEST_F(Gd32Reference, ReceiveOutputCannotOverwriteBorrowedTransmitPayload) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    alignas(nx_uart_rx_event_t) uint8_t bytes[64]{};
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(nx_uart_tx_prepare(&request, bytes, sizeof bytes, 100U),
              NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &request), NX_SUCCESS);
    USART_DATA(USART0) = 0x55U;
    irq(USART_STAT0_RBNE);
    size_t count = 99U;
    EXPECT_EQ(nx_uart_port_read_events(
                  &uart_face, reinterpret_cast<nx_uart_rx_event_t*>(bytes), 1U,
                  &count),
              NX_ERROR_INVALID);
    EXPECT_EQ(count, 99U);
    EXPECT_EQ(bytes[0], 0U);
    EXPECT_EQ(uart.queued, 1U);
}

TEST_F(Gd32Reference, ReceiveCountCannotOverwriteBorrowedTransmitDescriptor) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    uint8_t byte = 0x42U;
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(nx_uart_tx_prepare(&request, &byte, 1U, 100U), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &request), NX_SUCCESS);
    uint8_t output = 99U;
    EXPECT_EQ(nx_uart_port_read_bytes(&uart_face, &output, 1U, &request.length),
              NX_ERROR_INVALID);
    EXPECT_EQ(request.length, 1U);
    EXPECT_EQ(output, 99U);
}

TEST_F(Gd32Reference, ReceiveCountCannotOverwriteBorrowedTransmitPayload) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    alignas(size_t) uint8_t bytes[64]{};
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(nx_uart_tx_prepare(&request, bytes, sizeof bytes, 100U),
              NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &request), NX_SUCCESS);
    nx_uart_rx_event_t output{99U, 99U, 99U};
    EXPECT_EQ(nx_uart_port_read_events(&uart_face, &output, 1U,
                                       reinterpret_cast<size_t*>(bytes)),
              NX_ERROR_INVALID);
    EXPECT_EQ(output.byte, 99U);
}

TEST_F(Gd32Reference, StopClosesAdmissionAndDrainsWithoutFurtherPayloadReads) {
    ASSERT_NO_FATAL_FAILURE(start_uart());
    uint8_t bytes[]{0x42U, 0x43U};
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(nx_uart_tx_prepare(&request, bytes, sizeof bytes, 100U),
              NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart_face, &request), NX_SUCCESS);
    irq(USART_STAT0_TBE);
    USART_STAT0(USART0) = 0U;
    EXPECT_EQ(nx_uart_port_stop(&uart_face), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(USART_CTL0(USART0) & USART_CTL0_TBEIE, 0U);
    irq(USART_STAT0_TBE);
    EXPECT_EQ(USART_DATA(USART0), 0x42U);
    nx_uart_port_service(&uart_face);
    EXPECT_EQ(uart.active, &request);
    EXPECT_NE(uart.config, nullptr);
    irq(USART_STAT0_TC);
    nx_uart_port_service(&uart_face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_ERROR_CANCELLED);
    nx_uart_tx_request_t next{};
    nx_request_initialize(&next.base);
    ASSERT_EQ(nx_uart_tx_prepare(&next, bytes, sizeof bytes, 100U), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_uart_validate(&uart, &next), NX_ERROR_STATE);
    EXPECT_EQ(nx_uart_port_submit(&uart_face, &next), NX_ERROR_STATE);
    EXPECT_EQ(nx_uart_port_stop(&uart_face), NX_SUCCESS);
    EXPECT_EQ(uart.config, nullptr);
}

TEST_F(Gd32Reference, LockedSelectedGpioRejectsBeforeLatchOrModeWrites) {
    GPIO_LOCK(GPIOA) = GPIO_LOCK_LKK | GPIO_PIN_4;
    GPIO_BOP(GPIOA) = 0x55U;
    EXPECT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_BOP(GPIOA), 0x55U);
    EXPECT_EQ(GPIO_CTL(GPIOA), 0U);
    EXPECT_EQ(gpio.config, nullptr);
}

TEST_F(Gd32Reference, OpenDrainDetachesPushPullBeforePreloadingRelease) {
    gpio_config.output_type = GPIO_OTYPE_OD;
    GPIO_CTL(GPIOA) = UINT32_C(1) << 8U;
    GPIO_OMODE(GPIOA) = GPIO_PIN_5;
    GPIO_OSPD(GPIOA) = UINT32_C(3) << 8U;
    watch_gpio_detach = true;
    ASSERT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_SUCCESS);
    EXPECT_EQ(GPIO_OMODE(GPIOA), GPIO_PIN_4 | GPIO_PIN_5);
    EXPECT_EQ(GPIO_OSPD(GPIOA), UINT32_C(3) << 8U);
    EXPECT_EQ(gpio_type_writes, 1U);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & GPIO_PIN_4, GPIO_PIN_4);
    GPIO_ISTAT(GPIOA) = 0U;
    uint32_t sensed = GPIO_PIN_4;
    EXPECT_EQ(nx_gpio_port_read(&gpio_face, &sensed), NX_SUCCESS);
    EXPECT_EQ(sensed, 0U);
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA), UINT32_C(1) << 8U);
    EXPECT_EQ(GPIO_OMODE(GPIOA), GPIO_PIN_5);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & GPIO_PIN_4, 0U);
}

TEST_F(Gd32Reference, OpenDrainRejectsDroppedTypeBeforeEnablingOutput) {
    gpio_config.output_type = GPIO_OTYPE_OD;
    GPIO_CTL(GPIOA) = UINT32_C(1) << 8U;
    drop_gpio_type = true;
    EXPECT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_ERROR_IO);
    EXPECT_EQ(GPIO_CTL(GPIOA) & (UINT32_C(3) << 8U), 0U);
    EXPECT_EQ(gpio.config, &gpio_config);
    drop_gpio_type = false;
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
}

TEST_F(Gd32Reference, PrepareReadbackFailureRetainsGpioReceiptForCleanup) {
    gpio_mode_fault = true;
    gpio_mode_value = 0U;
    EXPECT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_ERROR_IO);
    EXPECT_EQ(gpio.config, &gpio_config);
    const uint32_t latch_command = GPIO_BOP(GPIOA);
    uint32_t sensed = UINT32_C(0xabcd);
    EXPECT_EQ(nx_gpio_port_write(&gpio_face, 0U, GPIO_PIN_4), NX_ERROR_STATE);
    EXPECT_EQ(nx_gpio_port_read(&gpio_face, &sensed), NX_ERROR_STATE);
    EXPECT_EQ(nx_gpio_port_toggle(&gpio_face, GPIO_PIN_4), NX_ERROR_STATE);
    EXPECT_EQ(sensed, UINT32_C(0xabcd));
    EXPECT_EQ(GPIO_BOP(GPIOA), latch_command);
    gpio_mode_fault = false;
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
    EXPECT_EQ(gpio.config, nullptr);
}

TEST_F(Gd32Reference, RestoreReadbackFailureKeepsGpioReceiptUntilRetry) {
    ASSERT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_SUCCESS);
    gpio_mode_fault = true;
    gpio_mode_value = 1U << 8U;
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_ERROR_IO);
    EXPECT_EQ(gpio.config, &gpio_config);
    const uint32_t latch_command = GPIO_BOP(GPIOA);
    uint32_t sensed = UINT32_C(0xabcd);
    EXPECT_EQ(nx_gpio_port_write(&gpio_face, 0U, GPIO_PIN_4), NX_ERROR_STATE);
    EXPECT_EQ(nx_gpio_port_read(&gpio_face, &sensed), NX_ERROR_STATE);
    EXPECT_EQ(nx_gpio_port_toggle(&gpio_face, GPIO_PIN_4), NX_ERROR_STATE);
    EXPECT_EQ(sensed, UINT32_C(0xabcd));
    EXPECT_EQ(GPIO_BOP(GPIOA), latch_command);
    gpio_mode_fault = false;
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA) & (3U << 8U), 0U);
    EXPECT_EQ(gpio.config, nullptr);
}

TEST_F(Gd32Reference, BankResetRejectsColdAccessAndDeniesRetriedOutput) {
    RCU_AHB1RST = RCU_AHB1RST_PARST;
    GPIO_BOP(GPIOA) = UINT32_C(0x55);
    EXPECT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_ERROR_STATE);
    EXPECT_EQ(gpio.config, nullptr);
    EXPECT_EQ(GPIO_BOP(GPIOA), UINT32_C(0x55));
    RCU_AHB1RST = 0U;
    if (gpio.config) {
        ASSERT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
    }
    ASSERT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_SUCCESS);

    RCU_AHB1RST = RCU_AHB1RST_PARST;
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_ERROR_IO);
    EXPECT_EQ(gpio.config, &gpio_config);
    EXPECT_EQ(nx_gpio_port_write(&gpio_face, GPIO_PIN_4, 0U), NX_ERROR_STATE);
    RCU_AHB1RST = 0U;
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
}

TEST_F(Gd32Reference, FailedBiasRestoreDoesNotReconnectPreviousOutput) {
    GPIO_CTL(GPIOA) = UINT32_C(1) << 8U;
    GPIO_PUD(GPIOA) = UINT32_C(1) << 8U;
    ASSERT_EQ(nx_gd32_gpio_prepare(&gpio, &gpio_config), NX_SUCCESS);
    drop_gpio_bias = true;
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_ERROR_IO);
    EXPECT_EQ(GPIO_CTL(GPIOA) & (UINT32_C(3) << 8U), 0U);
    EXPECT_EQ(nx_gpio_port_write(&gpio_face, GPIO_PIN_4, 0U), NX_ERROR_STATE);
    drop_gpio_bias = false;
    EXPECT_EQ(nx_gd32_gpio_close(&gpio), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA), UINT32_C(1) << 8U);
    EXPECT_EQ(GPIO_PUD(GPIOA), UINT32_C(1) << 8U);
}

extern "C" void __real_gpio_output_options_set(uint32_t port, uint8_t type,
                                               uint32_t speed, uint32_t mask);
extern "C" void __wrap_gpio_output_options_set(uint32_t port, uint8_t type,
                                               uint32_t speed, uint32_t mask) {
    ++gpio_type_writes;
    if (watch_gpio_detach) {
        EXPECT_EQ(GPIO_CTL(port) & (UINT32_C(3) << 8U), 0U);
        EXPECT_EQ(GPIO_BOP(port), GPIO_PIN_4);
        EXPECT_EQ(type, GPIO_OTYPE_OD);
    }
    if (!drop_gpio_type)
        __real_gpio_output_options_set(port, type, speed, mask);
}

extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return masks != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    const nx_arch_irq_state_t result{masks};
    masks = 1U;
    return result;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t saved) {
    masks = saved.value;
}
extern "C" void nx_arch_dsb(void) {
    if (drop_uart_baud && (USART_CTL0(USART0) & USART_CTL0_UEN))
        USART_BAUD(USART0) = 0;
    for (uint32_t port : {GPIOA, GPIOB}) {
        const uint32_t command = GPIO_BOP(port);
        GPIO_OCTL(port) =
            (GPIO_OCTL(port) | (command & 0xffffU)) & ~(command >> 16U);
    }
    if (drop_gpio_bias)
        GPIO_PUD(GPIOA) &= ~(UINT32_C(3) << 8U);
    if (gpio_mode_fault)
        GPIO_CTL(GPIOA) = (GPIO_CTL(GPIOA) & ~(3U << 8U)) | gpio_mode_value;
}
extern "C" void nx_arch_isb(void) {
}

extern "C" bool nx_gd32_model_irq_enabled(void) {
    return irq_enabled;
}
extern "C" bool nx_gd32_model_irq_pending(void) {
    return false;
}
extern "C" bool nx_gd32_model_irq_active(void) {
    return false;
}
extern "C" uint32_t nx_gd32_model_irq_priority(void) {
    return irq_priority;
}
extern "C" void nx_gd32_model_irq_set_priority(uint32_t value) {
    irq_priority = value;
}
extern "C" void nx_gd32_model_irq_enable(void) {
    irq_enabled = true;
}
extern "C" void nx_gd32_model_irq_disable(void) {
    irq_enabled = false;
}
extern "C" void nx_gd32_model_irq_clear(void) {
}
