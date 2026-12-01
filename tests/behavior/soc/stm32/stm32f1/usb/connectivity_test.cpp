/**
 * \file            connectivity_test.cpp
 * \brief           Actual F1 clock, VBUS, EP0 SETUP and stop contracts.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "connectivity_model.h"
#if defined(NX_TEST_F107_CDC)
#include "cdc_acm.h"
#endif
#include "drivers/usb/connectivity_device.h"
#include "system/platform.h"
#include <gtest/gtest.h>

RCC_TypeDef nx_f1_dwc_model_rcc;
GPIO_TypeDef nx_f1_dwc_model_gpio;
nx_native_usb_device_t nx_f1_dwc_model;

namespace {
constexpr unsigned dctl = 0x804U / 4U;
constexpr unsigned gccfg = 0x38U / 4U;
constexpr uint32_t floating = 0x44444444U;
bool irq_busy;

class ConnectivityDwc : public testing::Test {
  protected:
    nx_native_usb_device_t& model = nx_f1_dwc_model;
    nx_stm32f1_dwc_device_owner_t owner{};
    nx_usb_endpoint_t endpoints[5]{};
    nx_usb_event_t events[8]{};
    const nx_usb_endpoint_config_t plan[2]{
        {0U, true, NX_USB_PROFILE_CONTROL, 64U, 64U, 16U},
        {0U, false, NX_USB_PROFILE_CONTROL, 64U, 0U, 0U}};
    nx_stm32f1_dwc_device_config_t config{};
    const nx_usb_device_port_t port{&nx_usb_fs_device_ops, &model.controller};

    void SetUp() override {
        nx_f1_dwc_model_rcc = {};
        nx_f1_dwc_model_gpio = {};
        model = {};
        irq_busy = false;
        RCC->CR = RCC_CR_PLLON | RCC_CR_PLLRDY | RCC_CR_PLL2ON |
                  RCC_CR_PLL2RDY | RCC_CR_HSEON | RCC_CR_HSERDY;
        RCC->CFGR = RCC_CFGR_SWS_PLL | RCC_CFGR_PLLSRC | RCC_CFGR_PLLMULL9;
        RCC->CFGR2 = RCC_CFGR2_PREDIV1_DIV5 | RCC_CFGR2_PREDIV2_DIV5 |
                     RCC_CFGR2_PLL2MUL8 | RCC_CFGR2_PREDIV1SRC_PLL2;
        GPIOA->CRH = floating;
        model.hardware.registers[0x10U / 4U] = 1U << 31U;
        model.hardware.registers[0] = USB_OTG_GOTGCTL_BSVLD;
        model.hardware.endpoint_numbers = 4U;
        config = {endpoints, plan,  events,
                  2U,        8U,    {NX_IRQ_KERNEL_NONE, 68U, 4U, 0U},
                  128U,      1000U, 5000U,
                  64U,       5U};
    }

    nx_result_t start() {
        return nx_stm32f1_dwc_device_configure(&model.controller, &config,
                                               &owner);
    }

    nx_result_t stop() {
        return nx_stm32f1_dwc_device_close(&model.controller, &owner);
    }
};
} /* namespace */

extern "C" bool nx_f1_dwc_model_irq_busy(void) {
    return irq_busy;
}
extern "C" void nx_f1_dwc_model_bsrr(GPIO_TypeDef* registers, uint32_t value) {
    registers->ODR = (registers->ODR | (value & UINT16_MAX)) & ~(value >> 16U);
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
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t state) {
    (void)state;
}
extern "C" void nx_arch_dsb(void) {
}
extern "C" bool nx_stm32f1_system_live(void) {
    return true;
}
extern "C" nx_result_t nx_native_clock_advance(uint64_t elapsed) {
    (void)elapsed;
    return NX_ERROR_UNSUPPORTED;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return 100U;
}

TEST_F(ConnectivityDwc, SensedDeviceHandlesEp0SetupAndProvesDetach) {
    ASSERT_EQ(NX_SUCCESS, start());
    EXPECT_EQ(USB_OTG_GCCFG_PWRDWN | USB_OTG_GCCFG_VBUSBSEN,
              model.hardware.registers[gccfg]);
    EXPECT_EQ(0U, model.hardware.registers[dctl] & USB_OTG_DCTL_SDIS);
    EXPECT_TRUE(model.hardware.irq_enabled);
    EXPECT_EQ(OTG_FS_IRQn, model.controller.irq.irq_number);
    nx_native_usb_reset(&model);
    nx_usb_controller_irq(&model.controller);
    constexpr uint8_t setup[8] = {0x80U, 6U, 0U, 1U, 0U, 0U, 18U, 0U};
    ASSERT_EQ(NX_SUCCESS,
              nx_native_usb_receive(&model, 0U, setup, sizeof(setup), true));
    nx_usb_controller_irq(&model.controller);
    nx_usb_event_t observed[8]{};
    size_t count = 0U;
    ASSERT_EQ(NX_SUCCESS,
              nx_usb_device_read_events(&port, observed, 8U, &count));
    bool has_setup = false;
    for (size_t i = 0U; i < count; ++i)
        has_setup |= observed[i].kind == NX_USB_EVENT_SETUP;
    EXPECT_TRUE(has_setup);
    EXPECT_EQ(NX_SUCCESS, stop());
    EXPECT_NE(0U, model.hardware.registers[dctl] & USB_OTG_DCTL_SDIS);
    EXPECT_FALSE(model.hardware.irq_enabled);
    EXPECT_EQ(0U, model.hardware.registers[gccfg] &
                      (USB_OTG_GCCFG_PWRDWN | USB_OTG_GCCFG_VBUSBSEN));
    EXPECT_EQ(0U, RCC->AHBENR);
    EXPECT_EQ(floating, GPIOA->CRH);
}

TEST_F(ConnectivityDwc, MissingSensedVbusStaysSoftDisconnected) {
    model.hardware.registers[0] = 0U;
    EXPECT_EQ(NX_ERROR_STATE, start());
    EXPECT_NE(0U, model.hardware.registers[dctl] & USB_OTG_DCTL_SDIS);
    EXPECT_TRUE(owner.retained);
    EXPECT_EQ(NX_SUCCESS, stop());
    EXPECT_EQ(0U, RCC->AHBENR);
}

TEST_F(ConnectivityDwc, ClockIrqAndFailedDisconnectNeverGrantPads) {
    RCC->CFGR |= RCC_CFGR_OTGFSPRE;
    EXPECT_EQ(NX_ERROR_STATE, start());
    EXPECT_EQ(0U, RCC->AHBENR);
    RCC->CFGR &= ~static_cast<uint32_t>(RCC_CFGR_OTGFSPRE);
    irq_busy = true;
    EXPECT_EQ(NX_ERROR_BUSY, start());
    EXPECT_EQ(0U, RCC->AHBENR);
    irq_busy = false;
    model.hardware.hold_disconnect = true;
    EXPECT_EQ(NX_ERROR_IO, start());
    EXPECT_EQ(0U, RCC->APB2ENR);
    model.hardware.hold_disconnect = false;
    EXPECT_EQ(NX_SUCCESS, stop());
    EXPECT_EQ(0U, RCC->AHBENR);
}

TEST_F(ConnectivityDwc, AddressCommitAndResetObserveTheEs022ReadDelay) {
    ASSERT_EQ(NX_SUCCESS, start());
    model.hardware.delay_config_read = true;
    constexpr uint8_t setup[8] = {0U, 5U, 7U, 0U, 0U, 0U, 0U, 0U};
    ASSERT_EQ(NX_SUCCESS,
              nx_native_usb_receive(&model, 0U, setup, sizeof(setup), true));
    nx_usb_controller_irq(&model.controller);
    const uint64_t epoch = model.controller.snapshot.epoch;
    ASSERT_EQ(NX_SUCCESS, nx_usb_device_address(&port, epoch, 7U));
    nx_usb_endpoint_port_t in{&nx_usb_fs_endpoint_ops, &endpoints[0]};
    nx_usb_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_usb_in_prepare(&request, nullptr, 0U,
                                            NX_USB_STATUS, epoch, 200U));
    ASSERT_EQ(NX_SUCCESS, nx_usb_endpoint_submit(&in, &request));
    ASSERT_EQ(NX_SUCCESS, nx_native_usb_complete(&model, 0U, true));
    nx_usb_controller_irq(&model.controller);
    nx_usb_device_state_t state{};
    ASSERT_EQ(NX_SUCCESS, nx_usb_device_state(&port, &state));
    EXPECT_EQ(7U, state.address);
    nx_native_usb_reset(&model);
    nx_usb_controller_irq(&model.controller);
    ASSERT_EQ(NX_SUCCESS, nx_usb_device_state(&port, &state));
    EXPECT_EQ(0U, state.address);
    EXPECT_FALSE(model.hardware.early_config_read);
    EXPECT_EQ(NX_SUCCESS, stop());
}

class ConnectivityDwcDataPair : public ConnectivityDwc,
                                public testing::WithParamInterface<uint8_t> {};

TEST_P(ConnectivityDwcDataPair, OwnsSeparateLoansAndWithdrawsOnReset) {
    const uint8_t transfer = GetParam();
    const nx_usb_endpoint_config_t data_plan[]{
        plan[0],
        plan[1],
        {1U, true, transfer, 64U, 80U, 16U},
        {1U, false, transfer, 64U, 0U, 0U}};
    config.plan = data_plan;
    config.endpoint_count = 4U;
    ASSERT_EQ(NX_SUCCESS, start());
    const nx_usb_activation_port_t activation{&nx_usb_fs_activation_ops,
                                              &model.controller};
    const uint64_t epoch = model.controller.snapshot.epoch;
    ASSERT_EQ(NX_SUCCESS,
              nx_usb_activation_set(&activation, epoch, 0x81U, true));
    ASSERT_EQ(NX_SUCCESS,
              nx_usb_activation_set(&activation, epoch, 0x01U, true));
    const nx_usb_endpoint_port_t in{&nx_usb_fs_endpoint_ops, &endpoints[2]};
    const nx_usb_endpoint_port_t out{&nx_usb_fs_endpoint_ops, &endpoints[3]};
    const uint8_t payload[]{51U, 79U, 23U};
    uint8_t buffer[64]{};
    nx_usb_request_t tx{};
    nx_usb_request_t rx{};
    nx_request_initialize(&tx.base);
    nx_request_initialize(&rx.base);
    ASSERT_EQ(NX_SUCCESS, nx_usb_in_prepare(&tx, payload, sizeof(payload),
                                            NX_USB_DATA, 0U, 200U));
    ASSERT_EQ(NX_SUCCESS, nx_usb_out_prepare(&rx, buffer, sizeof(buffer),
                                             NX_USB_DATA, 0U, 200U));
    ASSERT_EQ(NX_SUCCESS, nx_usb_endpoint_submit(&in, &tx));
    ASSERT_EQ(NX_SUCCESS, nx_usb_endpoint_submit(&out, &rx));
    ASSERT_EQ(NX_SUCCESS, nx_native_usb_receive(&model, 1U, payload,
                                                sizeof(payload), false));
    ASSERT_EQ(NX_SUCCESS, nx_native_usb_complete(&model, 1U, false));
    nx_usb_controller_irq(&model.controller);
    EXPECT_EQ(NX_SUCCESS, rx.base.result);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&rx.base));
    EXPECT_EQ(payload[2], buffer[2]);
    EXPECT_NE(NX_REQUEST_SETTLED, nx_request_state(&tx.base));
    nx_native_usb_reset(&model);
    nx_usb_controller_irq(&model.controller);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&tx.base));
    EXPECT_EQ(NX_ERROR_CANCELLED, tx.base.result);
    EXPECT_EQ(NX_ERROR_STATE,
              nx_usb_activation_set(&activation, epoch, 0x81U, true));
    EXPECT_EQ(NX_SUCCESS, stop());
}

INSTANTIATE_TEST_SUITE_P(Reviewed, ConnectivityDwcDataPair,
                         testing::Values(NX_USB_PROFILE_BULK,
                                         NX_USB_PROFILE_INTERRUPT));

TEST_F(ConnectivityDwc, NotificationInOwnsItsFifoAndSettlesAfterWireAck) {
    const nx_usb_endpoint_config_t data_plan[]{
        plan[0],
        plan[1],
        {1U, true, NX_USB_PROFILE_BULK, 64U, 80U, 16U},
        {1U, false, NX_USB_PROFILE_BULK, 64U, 0U, 0U},
        {2U, true, NX_USB_PROFILE_INTERRUPT, 8U, 96U, 16U}};
    config.plan = data_plan;
    config.endpoint_count = 5U;
    ASSERT_EQ(NX_SUCCESS, start());
    const nx_usb_activation_port_t activation{&nx_usb_fs_activation_ops,
                                              &model.controller};
    const uint64_t epoch = model.controller.snapshot.epoch;
    ASSERT_EQ(NX_SUCCESS,
              nx_usb_activation_set(&activation, epoch, 0x82U, true));
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_usb_activation_set(&activation, epoch, 0x02U, true));
    const nx_usb_endpoint_port_t in{&nx_usb_fs_endpoint_ops, &endpoints[4]};
    const uint8_t payload[]{0xA1U, 0x20U, 7U};
    nx_usb_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_usb_in_prepare(&request, payload, sizeof(payload),
                                            NX_USB_DATA, 0U, 200U));
    ASSERT_EQ(NX_SUCCESS, nx_usb_endpoint_submit(&in, &request));
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    ASSERT_EQ(NX_SUCCESS, nx_native_usb_complete(&model, 2U, true));
    nx_usb_controller_irq(&model.controller);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_EQ(NX_SUCCESS, request.base.result);
    EXPECT_EQ(NX_SUCCESS, stop());
}

#if defined(STM32F107xC)
TEST_F(ConnectivityDwc, IsoInSelectsNextFrameAndDrainsAMissedPacket) {
    const nx_usb_endpoint_config_t iso_plan[]{
        plan[0],
        plan[1],
        {1U, true, NX_USB_PROFILE_ISOCHRONOUS, 32U, 80U, 16U}};
    config.plan = iso_plan;
    config.endpoint_count = 3U;
    ASSERT_EQ(NX_SUCCESS, start());
    const nx_usb_activation_port_t activation{&nx_usb_fs_activation_ops,
                                              &model.controller};
    const nx_usb_endpoint_port_t in{&nx_usb_fs_endpoint_ops, &endpoints[2]};
    ASSERT_EQ(NX_SUCCESS, nx_usb_activation_set(&activation,
                                                model.controller.snapshot.epoch,
                                                0x81U, true));

    constexpr unsigned frame_register = 0x808U / 4U;
    constexpr unsigned global_interrupt = 0x014U / 4U;
    constexpr unsigned in_control = 0x920U / 4U;
    constexpr unsigned in_size = 0x930U / 4U;
    constexpr uint32_t incomplete_in = 1U << 20U;
    const uint8_t bytes[]{1U, 2U, 3U};
    nx_usb_request_t request{};
    nx_request_initialize(&request.base);
    auto submit = [&]() {
        ASSERT_EQ(NX_SUCCESS, nx_usb_in_prepare(&request, bytes, sizeof(bytes),
                                                NX_USB_DATA, 0U, 200U));
        ASSERT_EQ(NX_SUCCESS, nx_usb_endpoint_submit(&in, &request));
    };

    model.hardware.registers[frame_register] = 4U << 8U;
    ASSERT_NO_FATAL_FAILURE(submit());
    EXPECT_EQ(1U, (model.hardware.registers[in_control] >> 16U) & 1U);
    EXPECT_EQ((1U << 29U) | (1U << 19U) | 3U,
              model.hardware.registers[in_size]);
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_usb_endpoint_stall(&in, true));
    model.hardware.registers[global_interrupt] |= incomplete_in;
    nx_usb_controller_irq(&model.controller);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));

    model.hardware.registers[frame_register] = 5U << 8U;
    model.hardware.hold_disable = true;
    model.hardware.registers[global_interrupt] |= incomplete_in;
    nx_usb_controller_irq(&model.controller);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_EQ(&request, endpoints[2].request);
    model.hardware.hold_disable = false;
    ASSERT_EQ(NX_SUCCESS, nx_usb_device_service(&port));
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_IO, request.base.result);
    EXPECT_EQ(nullptr, endpoints[2].request);

    ASSERT_NO_FATAL_FAILURE(submit());
    EXPECT_EQ(0U, (model.hardware.registers[in_control] >> 16U) & 1U);
    ASSERT_EQ(NX_SUCCESS, nx_native_usb_complete(&model, 1U, true));
    nx_usb_controller_irq(&model.controller);
    nx_result_t terminal = NX_ERROR_IO;
    size_t moved = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &moved));
    EXPECT_EQ(NX_SUCCESS, terminal);
    EXPECT_EQ(sizeof(bytes), moved);
    EXPECT_EQ(NX_SUCCESS, stop());
}
#endif

#if defined(NX_TEST_F107_CDC)
TEST_F(ConnectivityDwc, OfficialCdcUsesStatusBoundaryAndCompletesZlp) {
    const nx_usb_endpoint_config_t data_plan[]{
        plan[0],
        plan[1],
        {1U, true, NX_USB_PROFILE_BULK, 64U, 80U, 16U},
        {1U, false, NX_USB_PROFILE_BULK, 64U, 0U, 0U},
        {2U, true, NX_USB_PROFILE_INTERRUPT, 8U, 96U, 16U}};
    config.plan = data_plan;
    config.endpoint_count = 5U;
    ASSERT_EQ(NX_SUCCESS, start());
    nx_usb_endpoint_port_t faces[5]{};
    nx_usb_endpoint_profile_t geometry[5]{};
    for (size_t i = 0U; i < 5U; ++i) {
        faces[i] = {&nx_usb_fs_endpoint_ops, &endpoints[i]};
        const auto& direction = endpoints[i];
        geometry[i] = {
            &faces[i], direction.max_packet, direction.number, direction.in,
            static_cast<nx_usb_profile_transfer_t>(direction.transfer)};
    }
    const nx_usb_device_profile_t profile{
        &port,
        geometry,
        5U,
        48000000U,
        320U,
        64U,
        4U,
        NX_USB_PROFILE_DEVICE,
        NX_USB_PROFILE_FULL_SPEED,
        NX_USB_PROFILE_INTERNAL_FS,
        NX_USB_PROFILE_PIO,
        {&nx_usb_fs_setup_decision_ops, &model.controller}};
    const nx_usb_activation_port_t activation{&nx_usb_fs_activation_ops,
                                              &model.controller};
    ASSERT_EQ(NX_SUCCESS, nx_test_f107_cdc_start(&profile, &activation));
    struct Cleanup {
        ~Cleanup() {
            EXPECT_EQ(NX_SUCCESS, nx_test_f107_cdc_stop());
        }
    } cleanup;
    auto setup = [&](const uint8_t(&packet)[8]) {
        ASSERT_EQ(NX_SUCCESS,
                  nx_native_usb_receive(&model, 0U, packet, 8U, true));
        nx_usb_controller_irq(&model.controller);
        ASSERT_EQ(NX_SUCCESS, nx_test_f107_cdc_step());
    };
    auto complete = [&](uint8_t number, bool in) {
        ASSERT_EQ(NX_SUCCESS, nx_native_usb_complete(&model, number, in));
        nx_usb_controller_irq(&model.controller);
        ASSERT_EQ(NX_SUCCESS, nx_test_f107_cdc_step());
    };
    auto status_out = [&]() {
        ASSERT_EQ(NX_SUCCESS,
                  nx_native_usb_receive(&model, 0U, nullptr, 0U, false));
        ASSERT_NO_FATAL_FAILURE(complete(0U, false));
    };
    ASSERT_NO_FATAL_FAILURE(setup({0x80U, 6U, 0U, 2U, 0U, 0U, 9U, 0U}));
    ASSERT_NE(nullptr, endpoints[0].request);
    ASSERT_EQ(9U, endpoints[0].request->length);
    EXPECT_EQ(67U, endpoints[0].request->in[2]);
    EXPECT_EQ(2U, endpoints[0].request->in[4]);
    ASSERT_NO_FATAL_FAILURE(complete(0U, true));
    ASSERT_NO_FATAL_FAILURE(status_out());
    ASSERT_NO_FATAL_FAILURE(setup({0U, 5U, 1U, 0U, 0U, 0U, 0U, 0U}));
    ASSERT_NO_FATAL_FAILURE(complete(0U, true));
    ASSERT_NO_FATAL_FAILURE(setup({0U, 9U, 1U, 0U, 0U, 0U, 0U, 0U}));
    ASSERT_NE(nullptr, endpoints[0].request);
    EXPECT_EQ(nullptr, endpoints[3].request);
    EXPECT_EQ(nullptr, endpoints[4].request);
    ASSERT_NO_FATAL_FAILURE(complete(0U, true));
    ASSERT_NE(nullptr, endpoints[3].request);
    ASSERT_NE(nullptr, endpoints[4].request);
    ASSERT_EQ(8U, endpoints[4].request->length);
    const uint8_t notification[]{0xA1U, 0x20U, 0U, 0U, 0U, 0U, 2U, 0U};
    for (size_t i = 0U; i < sizeof(notification); ++i)
        EXPECT_EQ(notification[i], endpoints[4].request->in[i]);
    ASSERT_NO_FATAL_FAILURE(complete(2U, true));
    ASSERT_NE(nullptr, endpoints[4].request);
    ASSERT_EQ(2U, endpoints[4].request->length);
    EXPECT_EQ(0U, endpoints[4].request->in[0]);
    EXPECT_EQ(0U, endpoints[4].request->in[1]);
    ASSERT_NO_FATAL_FAILURE(complete(2U, true));
    EXPECT_EQ(nullptr, endpoints[4].request);

    ASSERT_NO_FATAL_FAILURE(setup({0x21U, 0x20U, 0U, 0U, 0U, 0U, 7U, 0U}));
    const uint8_t coding[]{0x80U, 0x25U, 0U, 0U, 0U, 0U, 8U};
    ASSERT_EQ(NX_SUCCESS,
              nx_native_usb_receive(&model, 0U, coding, sizeof(coding), false));
    ASSERT_NO_FATAL_FAILURE(complete(0U, false));
    ASSERT_NE(nullptr, endpoints[0].request);
    ASSERT_EQ(NX_USB_STATUS, endpoints[0].request->stage);
    ASSERT_NO_FATAL_FAILURE(complete(0U, true));
    ASSERT_NO_FATAL_FAILURE(setup({0xA1U, 0x21U, 0U, 0U, 0U, 0U, 7U, 0U}));
    ASSERT_NE(nullptr, endpoints[0].request);
    ASSERT_EQ(7U, endpoints[0].request->length);
    for (size_t i = 0U; i < sizeof(coding); ++i)
        EXPECT_EQ(coding[i], endpoints[0].request->in[i]);
    ASSERT_NO_FATAL_FAILURE(complete(0U, true));
    ASSERT_NO_FATAL_FAILURE(status_out());

    uint8_t data[64]{};
    data[63] = 0xA5U;
    ASSERT_EQ(NX_SUCCESS,
              nx_native_usb_receive(&model, 1U, data, sizeof(data), false));
    ASSERT_NO_FATAL_FAILURE(complete(1U, false));
    ASSERT_NE(nullptr, endpoints[2].request);
    ASSERT_EQ(sizeof(data), endpoints[2].request->length);
    EXPECT_EQ(data[63], endpoints[2].request->in[63]);
    ASSERT_NO_FATAL_FAILURE(complete(1U, true));
    ASSERT_NE(nullptr, endpoints[2].request);
    EXPECT_EQ(0U, endpoints[2].request->length);
    EXPECT_EQ(nullptr, endpoints[3].request);
    ASSERT_NO_FATAL_FAILURE(complete(1U, true));
    EXPECT_NE(nullptr, endpoints[3].request);
    EXPECT_EQ(NX_SUCCESS, nx_test_f107_cdc_stop());
    EXPECT_EQ(nullptr, endpoints[3].request);
    EXPECT_EQ(NX_SUCCESS, stop());
}
#endif
