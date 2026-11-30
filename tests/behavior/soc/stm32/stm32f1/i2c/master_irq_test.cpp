/**
 * \file            master_irq_test.cpp
 * \brief           F103 I2C master IRQ, finite DMA and source retirement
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
constexpr uint32_t ovr = 1U << 11U;
constexpr uint32_t master_busy = 3U;
constexpr uint32_t wires = GPIO_IDR_IDR6 | GPIO_IDR_IDR7;
constexpr uint32_t dma_requests = I2C_CR2_DMAEN | I2C_CR2_LAST;
constexpr uint32_t dma_configuration =
    DMA_CCR_DIR | DMA_CCR_MINC | DMA_CCR_TEIE | DMA_CCR_TCIE;
constexpr uint32_t dma_sources = DMA_CCR_TCIE | DMA_CCR_HTIE | DMA_CCR_TEIE;
constexpr uint32_t dma_events = DMA_ISR_TCIF6 | DMA_ISR_HTIF6 | DMA_ISR_TEIF6;
constexpr uint32_t dma_neighbor = DMA_ISR_GIF7 | DMA_ISR_TCIF7;
constexpr uint32_t dma_rx_events =
    DMA_ISR_TCIF7 | DMA_ISR_HTIF7 | DMA_ISR_TEIF7;
constexpr uint32_t dma_rx_neighbor = DMA_ISR_GIF6 | dma_events;
constexpr uint32_t dma_rx_control =
    DMA_CCR_MINC | DMA_CCR_TEIE | DMA_CCR_TCIE | DMA_CCR_PL_Msk;
nx_time_us_t now;
bool retirement_blocked;
bool refuse_source_withdrawal;
bool late_pending_error;
bool scl_hold_blocked;
bool scl_release_blocked;
bool refuse_dma_disable;
bool late_pending_dma;
uint32_t rx_disable_control;
unsigned retirements;
struct Window {
    uint32_t control;
    bool held;
    uint32_t control2;
    uint32_t dma_control;
    uint32_t dma_rx_control;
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
Vector dma_vector;
Vector dma_rx_vector;
Vector& vector(IRQn_Type irq) {
    if (irq == DMA1_Channel6_IRQn)
        return dma_vector;
    if (irq == DMA1_Channel7_IRQn)
        return dma_rx_vector;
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

    void reset_model() {
        now = 10U;
        retirements = 0U;
        retirement_blocked = false;
        refuse_source_withdrawal = false;
        late_pending_error = false;
        scl_hold_blocked = false;
        scl_release_blocked = false;
        refuse_dma_disable = false;
        late_pending_dma = false;
        rx_disable_control = 0U;
        address_count = 0U;
        read_count = 0U;
        f103_i2c = {};
        f103_i2c_afio = {};
        f103_i2c_rcc = {};
        f103_i2c_rcc.CR = RCC_CR_HSION | RCC_CR_HSIRDY;
        f103_i2c_gpio = {};
        f103_i2c_gpio.CRL = UINT32_C(0x44444444);
        f103_i2c_gpio.IDR = wires;
        f103_i2c_dma = {};
        f103_i2c_dma_tx = {};
        f103_i2c_dma_rx = {};
        event = {0U, 0U, 0U, 9U};
        error = {0U, 0U, 0U, 8U};
        dma_vector = {0U, 0U, 0U, 7U};
        dma_rx_vector = {0U, 0U, 0U, 6U};
        nx_request_initialize(&request.base);
    }
    void SetUp() override {
        reset_model();
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_open(&state, &cold, nullptr));
    }
    void submit(size_t count, nx_time_us_t deadline = 100U) {
        ASSERT_EQ(NX_SUCCESS,
                  nx_i2c_request_prepare(&request, messages, count, deadline));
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
    void use_ten_bit_endpoint() {
        target.address = 0x2a5U;
        target.address_bits = 10U;
    }
    void begin_ten_bit_combined(size_t length) {
        use_ten_bit_endpoint();
        messages[0] = nx_i2c_message_write(payload, sizeof(payload));
        messages[1] = nx_i2c_message_read(input, length);
        ASSERT_NO_FATAL_FAILURE(submit(2U));
        irq(sb);
        ASSERT_EQ(0xf4U, registers[data]);
        irq(add10);
        ASSERT_EQ(0xa5U, registers[data]);
        irq(addr);
        ASSERT_EQ(1U, address_count);
        EXPECT_FALSE(addresses[0].held);
        irq(txe);
        EXPECT_EQ(11U, registers[data]);
        irq(btf);
        EXPECT_EQ(29U, registers[data]);
        EXPECT_EQ(0U, registers[cr1] & (start_bit | stop_bit));
        irq(btf);
        ASSERT_NE(0U, registers[cr1] & start_bit);
        EXPECT_EQ(0U, registers[cr1] & stop_bit);
    }
    void address_ten_bit_combined_read() {
        irq(sb);
        ASSERT_EQ(0xf5U, registers[data]);
        EXPECT_EQ(0U, registers[cr1] & stop_bit);
        irq(addr);
        ASSERT_EQ(2U, address_count);
    }
    void retire_stop() {
        ASSERT_NE(0U, registers[cr1] & stop_bit);
        nx_i2c_port_service(&bus);
        ASSERT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
        registers[cr1] &= ~stop_bit;
        irq(0U, 0U);
        nx_i2c_port_service(&bus);
    }
};

class F103TenBitCombined : public F103MasterIrq,
                           public testing::WithParamInterface<size_t> {};

class F103MasterDmaWrite : public F103MasterIrq {
  protected:
    const nx_dma_memory_region_t memory{reinterpret_cast<uintptr_t>(payload),
                                        sizeof(payload), NX_DMA_MEMORY_READ};
    nx_i2c_v1_dma_t dma{};

    void SetUp() override {
        reset_model();
        RCC->AHBENR = RCC_AHBENR_DMA1EN;
        DMA1_Channel7->CCR = DMA_CCR_EN | DMA_CCR_TEIE;
        DMA1->ISR = dma_neighbor;
        dma.tx.control = &DMA1_Channel6->CCR;
        dma.tx.count = &DMA1_Channel6->CNDTR;
        dma.tx.peripheral = &DMA1_Channel6->CPAR;
        dma.tx.memory = &DMA1_Channel6->CMAR;
        dma.tx.flags = &DMA1->ISR;
        dma.tx.clear = &DMA1->IFCR;
        dma.tx.configuration = dma_configuration;
        dma.tx.flag_shift = DMA_ISR_GIF6_Pos;
        dma.tx.publisher = DMA1_Channel6_IRQn;
        dma.regions = &memory;
        dma.region_count = 1U;
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_open(&state, &cold, &dma));
        messages[0] = nx_i2c_message_write(payload, sizeof(payload));
    }

    void begin_tx() {
        ASSERT_NO_FATAL_FAILURE(submit(1U));
        EXPECT_EQ(0U, registers[cr2] & dma_requests);
        irq(sb);
        ASSERT_EQ(0xa4U, registers[data]);
        irq(addr);
        ASSERT_EQ(1U, address_count);
        EXPECT_EQ(I2C_CR2_DMAEN, addresses[0].control2 & dma_requests);
        EXPECT_EQ(0U, addresses[0].control2 & I2C_CR2_ITBUFEN);
        EXPECT_EQ(dma_configuration | DMA_CCR_EN, addresses[0].dma_control);
        EXPECT_EQ(sizeof(payload), DMA1_Channel6->CNDTR);
        EXPECT_EQ(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&I2C1->DR)),
                  DMA1_Channel6->CPAR);
        EXPECT_EQ(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(payload)),
                  DMA1_Channel6->CMAR);
    }

    void dma_irq(uint32_t flags, uint32_t remaining) {
        DMA1_Channel6->CNDTR = remaining;
        DMA1->ISR |= flags | DMA_ISR_GIF6;
        nx_i2c_v1_dma_irq(&state, false);
        EXPECT_EQ(dma_neighbor, DMA1->ISR & dma_neighbor);
        EXPECT_EQ(DMA_CCR_EN | DMA_CCR_TEIE, DMA1_Channel7->CCR);
    }

    void bound_error(nx_result_t expected, size_t count) {
        ASSERT_EQ(NX_SUCCESS,
                  nx_i2c_request_prepare(&request, messages, count, 100U));
        EXPECT_EQ(expected, nx_i2c_endpoint_submit(&endpoint, &request));
        EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
        EXPECT_EQ(I2C_CR1_PE, registers[cr1]);
        EXPECT_EQ(8U, registers[cr2]);
        EXPECT_EQ(0U, DMA1_Channel6->CCR | DMA1_Channel6->CNDTR |
                          DMA1_Channel6->CMAR | DMA1_Channel6->CPAR);
    }
};

class F103MasterDmaRead : public F103MasterIrq {
  protected:
    static constexpr uint8_t guard = 0xccU;
    static constexpr nx_time_us_t deadline = 40000U;
    bool nack_after_eot_one{};
    uint8_t storage[NX_I2C_BOUNDED_MAX_MESSAGE_BYTES + 2U]{};
    uint8_t* const destination = storage + 1U;
    const nx_dma_memory_region_t memory[2]{
        {reinterpret_cast<uintptr_t>(destination),
         NX_I2C_BOUNDED_MAX_MESSAGE_BYTES, NX_DMA_MEMORY_WRITE},
        {reinterpret_cast<uintptr_t>(input), sizeof(input),
         NX_DMA_MEMORY_READ}};
    const nx_i2c_v1_dma_t dma{{},
                              {&DMA1_Channel7->CCR, &DMA1_Channel7->CNDTR,
                               &DMA1_Channel7->CPAR, &DMA1_Channel7->CMAR,
                               nullptr, &DMA1->ISR, &DMA1->IFCR, dma_rx_control,
                               DMA_ISR_GIF7_Pos, DMA1_Channel7_IRQn},
                              memory,
                              2U};

    void SetUp() override {
        reset_model();
        RCC->AHBENR = RCC_AHBENR_DMA1EN;
        DMA1_Channel6->CCR = DMA_CCR_EN | DMA_CCR_TEIE;
        DMA1_Channel6->CNDTR = 9U;
        DMA1_Channel6->CPAR = 0x40004404U;
        DMA1_Channel6->CMAR = 0x20000100U;
        DMA1->ISR = dma_rx_neighbor;
        dma_vector = {1U, 1U, 0U, 7U};
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_open(&state, &cold, &dma));
        EXPECT_EQ(1U, dma_rx_vector.enabled);
        EXPECT_EQ(0U, dma_rx_vector.priority);
        expect_neighbor();
    }

    void expect_neighbor() {
        EXPECT_EQ(dma_rx_neighbor, DMA1->ISR & dma_rx_neighbor);
        EXPECT_EQ(DMA_CCR_EN | DMA_CCR_TEIE, DMA1_Channel6->CCR);
        EXPECT_EQ(9U, DMA1_Channel6->CNDTR);
        EXPECT_EQ(0x40004404U, DMA1_Channel6->CPAR);
        EXPECT_EQ(0x20000100U, DMA1_Channel6->CMAR);
        EXPECT_EQ(1U, dma_vector.enabled);
        EXPECT_EQ(1U, dma_vector.pending);
        EXPECT_EQ(7U, dma_vector.priority);
    }

    void begin_rx(size_t length = 3U) {
        address_count = 0U;
        storage[0] = guard;
        destination[length] = guard;
        messages[0] = nx_i2c_message_read(destination, length);
        ASSERT_NO_FATAL_FAILURE(submit(1U, deadline));
        irq(sb);
        ASSERT_EQ(0xa5U, registers[data]);
        irq(addr);
        ASSERT_EQ(1U, address_count);
        EXPECT_EQ(ack_bit,
                  addresses[0].control & (ack_bit | pos_bit | stop_bit));
        EXPECT_EQ(dma_requests, addresses[0].control2 & dma_requests);
        EXPECT_EQ(0U, addresses[0].control2 & I2C_CR2_ITBUFEN);
        EXPECT_FALSE(addresses[0].held);
        EXPECT_EQ(dma_rx_control | DMA_CCR_EN, addresses[0].dma_rx_control);
        EXPECT_EQ(length, DMA1_Channel7->CNDTR);
        EXPECT_EQ(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&I2C1->DR)),
                  DMA1_Channel7->CPAR);
        EXPECT_EQ(
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(destination)),
            DMA1_Channel7->CMAR);
    }

    void receive_byte(uint8_t byte, bool expected_ack) {
        ASSERT_EQ(I2C_CR2_DMAEN, registers[cr2] & I2C_CR2_DMAEN);
        ASSERT_NE(0U, DMA1_Channel7->CCR & DMA_CCR_EN);
        ASSERT_NE(0U, DMA1_Channel7->CNDTR);
        ASSERT_LE(DMA1_Channel7->CNDTR, messages[0].length);
        ASSERT_EQ(0U, registers[cr1] & (start_bit | stop_bit));
        registers[data] = byte;
        irq(rxne);
        ASSERT_EQ(0U, read_count);
        EXPECT_EQ(expected_ack,
                  (registers[cr1] & ack_bit) != 0U && !nack_after_eot_one);
        /* RM0008 26.3.7, the penultimate DMA read signals EOT_1. */
        const size_t index = messages[0].length - DMA1_Channel7->CNDTR;
        destination[index] = static_cast<uint8_t>(registers[data]);
        --DMA1_Channel7->CNDTR;
        nack_after_eot_one =
            DMA1_Channel7->CNDTR == 1U && (registers[cr2] & I2C_CR2_LAST) != 0U;
        registers[sr1] = 0U;
        now += 113U;
    }

    void dma_irq(uint32_t flags) {
        DMA1->ISR |= flags | DMA_ISR_GIF7;
        nx_i2c_v1_dma_irq(&state, true);
        expect_neighbor();
    }

    void bound_error(nx_result_t expected, size_t count = 1U) {
        ASSERT_EQ(NX_SUCCESS,
                  nx_i2c_request_prepare(&request, messages, count, 100U));
        EXPECT_EQ(expected, nx_i2c_endpoint_submit(&endpoint, &request));
        EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
        EXPECT_EQ(I2C_CR1_PE, registers[cr1]);
        EXPECT_EQ(8U, registers[cr2]);
        expect_channel_released();
        expect_neighbor();
    }

    void expect_channel_released() {
        EXPECT_EQ(0U, DMA1_Channel7->CCR | DMA1_Channel7->CNDTR |
                          DMA1_Channel7->CMAR | DMA1_Channel7->CPAR);
        EXPECT_EQ(0U, DMA1->ISR & (DMA_ISR_GIF7 | dma_rx_events));
    }
};

class F103DmaReadLengths : public F103MasterDmaRead,
                           public testing::WithParamInterface<size_t> {};
} /* namespace */

extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}

extern "C" {
I2C_TypeDef f103_i2c{};
RCC_TypeDef f103_i2c_rcc{};
AFIO_TypeDef f103_i2c_afio{};
GPIO_TypeDef f103_i2c_gpio{};
DMA_TypeDef f103_i2c_dma{};
DMA_Channel_TypeDef f103_i2c_dma_tx{};
DMA_Channel_TypeDef f103_i2c_dma_rx{};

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
    if (field == &DMA1->IFCR) {
        nx_test_f103_i2c_dma_ack(field, value);
        return;
    }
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
    EXPECT_LT(address_count, 2U);
    if (address_count < 2U) {
        addresses[address_count++] = {I2C1->CR1, scl_is_held(), I2C1->CR2,
                                      DMA1_Channel6->CCR, DMA1_Channel7->CCR};
    }
}

uint8_t nx_test_f103_i2c_read_data(void) {
    EXPECT_LT(read_count, 4U);
    if (read_count < 4U) {
        reads[read_count++] = {I2C1->CR1, scl_is_held(), I2C1->CR2,
                               DMA1_Channel6->CCR, DMA1_Channel7->CCR};
    }
    return static_cast<uint8_t>(0x30U + read_count);
}

void nx_test_f103_i2c_dma_ack(volatile uint32_t* field, uint32_t mask) {
    EXPECT_EQ(&DMA1->IFCR, field);
    EXPECT_TRUE((mask & ~dma_events) == 0U || (mask & ~dma_rx_events) == 0U);
    DMA1->IFCR = mask;
    DMA1->ISR &= ~mask;
    if ((DMA1->ISR & dma_events) == 0U)
        DMA1->ISR &= ~static_cast<uint32_t>(DMA_ISR_GIF6);
    if ((DMA1->ISR & dma_rx_events) == 0U)
        DMA1->ISR &= ~static_cast<uint32_t>(DMA_ISR_GIF7);
}

void nx_test_f103_i2c_dma_disable(volatile uint32_t* field, uint32_t mask) {
    EXPECT_TRUE(field == &DMA1_Channel6->CCR || field == &DMA1_Channel7->CCR);
    if (field == &DMA1_Channel7->CCR && (*field & DMA_CCR_EN) != 0U)
        rx_disable_control = I2C1->CR1;
    if (refuse_dma_disable)
        mask &= ~static_cast<uint32_t>(DMA_CCR_EN);
    *field &= ~mask;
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
    vector(irq).pending =
        (late_pending_error && irq == I2C1_ER_IRQn) ||
                (late_pending_dma &&
                 (irq == DMA1_Channel6_IRQn || irq == DMA1_Channel7_IRQn))
            ? 1U
            : 0U;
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
    use_ten_bit_endpoint();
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
    use_ten_bit_endpoint();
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

TEST_P(F103TenBitCombined, SendsRepeatedReadHeaderAndPreservesShortReadWindow) {
    const size_t length = GetParam();
    ASSERT_NO_FATAL_FAILURE(begin_ten_bit_combined(length));
    ASSERT_NO_FATAL_FAILURE(address_ten_bit_combined_read());

    const uint32_t address_flags = length == 1U   ? 0U
                                   : length == 2U ? ack_bit | pos_bit
                                                  : ack_bit;
    EXPECT_EQ(address_flags, addresses[1].control & (ack_bit | pos_bit));
    EXPECT_EQ(length <= 2U, addresses[1].held);
    if (length > 1U) {
        EXPECT_EQ(0U, registers[cr1] & stop_bit);
        irq(rxne);
        EXPECT_EQ(0U, read_count);
        irq(btf);
        ASSERT_EQ(length - 1U, read_count);
        EXPECT_TRUE(reads[0].held);
        EXPECT_EQ(0U, reads[0].control & ack_bit);
        if (length == 3U) {
            EXPECT_EQ(0U, reads[0].control & stop_bit);
            EXPECT_TRUE(reads[1].held);
        }
        EXPECT_NE(0U, reads[length - 2U].control & stop_bit);
    }
    EXPECT_FALSE(scl_is_held());
    EXPECT_NE(0U, registers[cr1] & stop_bit);
    irq(rxne);
    ASSERT_EQ(length, read_count);
    EXPECT_FALSE(reads[length - 1U].held);
    EXPECT_NE(0U, reads[length - 1U].control & stop_bit);
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, sizeof(payload) + length));
    for (size_t index = 0U; index < length; ++index) {
        EXPECT_EQ(0x31U + index, input[index]);
    }
    EXPECT_EQ(0xccU, input[length]);
    EXPECT_EQ(0U, retirements);
}

INSTANTIATE_TEST_SUITE_P(ShortReads, F103TenBitCombined,
                         testing::Values(1U, 2U, 3U));

TEST_F(F103MasterIrq, TenBitCombinedRestartTimeoutRetainsLoanUntilLocalReset) {
    ASSERT_NO_FATAL_FAILURE(begin_ten_bit_combined(2U));
    registers[cr1] &= ~start_bit;
    retirement_blocked = true;
    now = 100U;
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(1U, retirements);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    irq(sb | btf | rxne);
    EXPECT_EQ(29U, registers[data]);
    EXPECT_EQ(0U, read_count);
    retirement_blocked = false;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_TIMEOUT, sizeof(payload)));
    EXPECT_EQ(swrst_bit, registers[cr1]);
    EXPECT_EQ(0xccU, input[0]);
}

TEST_F(F103MasterIrq, TenBitCombinedOverrunPreservesAcknowledgedWritePrefix) {
    ASSERT_NO_FATAL_FAILURE(begin_ten_bit_combined(3U));
    ASSERT_NO_FATAL_FAILURE(address_ten_bit_combined_read());
    irq(ovr | btf | rxne);
    ASSERT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    irq(rxne);
    EXPECT_EQ(0U, read_count);
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, sizeof(payload)));
    EXPECT_EQ(0xccU, input[0]);
}

TEST_F(F103MasterIrq, TenBitCombinedCancelWithdrawsReadBeforeSettlement) {
    ASSERT_NO_FATAL_FAILURE(begin_ten_bit_combined(2U));
    ASSERT_NO_FATAL_FAILURE(address_ten_bit_combined_read());
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_cancel(&bus, &request));
    irq(btf | rxne);
    EXPECT_EQ(0U, read_count);
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_CANCELLED, sizeof(payload)));
    EXPECT_EQ(0xccU, input[0]);
}

TEST_F(F103MasterIrq, TenBitAdmissionRejectsUnreviewedShapeAndOversize) {
    use_ten_bit_endpoint();
    ASSERT_EQ(NX_SUCCESS, nx_i2c_request_prepare(&request, messages, 2U, 100U));
    EXPECT_EQ(NX_ERROR_UNSUPPORTED,
              nx_i2c_endpoint_submit(&endpoint, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));

    uint8_t oversized[NX_I2C_BOUNDED_MAX_MESSAGE_BYTES + 1U]{};
    messages[1] = nx_i2c_message_read(oversized, sizeof(oversized));
    ASSERT_EQ(NX_SUCCESS, nx_i2c_request_prepare(&request, messages, 2U, 100U));
    EXPECT_EQ(NX_ERROR_UNSUPPORTED,
              nx_i2c_endpoint_submit(&endpoint, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(1U, registers[cr1]);
    EXPECT_EQ(8U, registers[cr2]);
    EXPECT_EQ(0U, registers[data]);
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

TEST_F(F103MasterDmaWrite, RequestsBeforeAddressReleaseAndWaitsForBtfAndStop) {
    ASSERT_NO_FATAL_FAILURE(begin_tx());
    irq(txe);
    EXPECT_EQ(0xa4U, registers[data]);
    irq(btf);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);

    registers[sr1] = txe;
    dma_irq(DMA_ISR_TCIF6, 0U);
    EXPECT_EQ(0U, registers[cr2] & dma_requests);
    EXPECT_EQ(0U, DMA1_Channel6->CCR & (DMA_CCR_EN | dma_sources));
    EXPECT_EQ(0U, DMA1->ISR & dma_events);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    nx_i2c_port_service(&bus);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));

    irq(btf | txe);
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, sizeof(payload)));
    EXPECT_EQ(0U, DMA1_Channel6->CCR | DMA1_Channel6->CNDTR |
                      DMA1_Channel6->CPAR | DMA1_Channel6->CMAR);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_close(&state, &cold));
    EXPECT_EQ(0U, dma_vector.enabled);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_open(&state, &cold, &dma));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_close(&state, &cold));
    EXPECT_EQ(RCC_AHBENR_DMA1EN, RCC->AHBENR & RCC_AHBENR_DMA1EN);
    EXPECT_EQ(DMA_CCR_EN | DMA_CCR_TEIE, DMA1_Channel7->CCR);
    EXPECT_EQ(dma_neighbor, DMA1->ISR & dma_neighbor);
}

TEST_F(F103MasterDmaWrite, AddressNackWithoutDmaRequestReportsZeroBytes) {
    ASSERT_NO_FATAL_FAILURE(submit(1U));
    irq(sb);
    irq(af);
    EXPECT_EQ(0U, address_count);
    EXPECT_EQ(0U, registers[cr2] & dma_requests);
    EXPECT_EQ(0U, DMA1_Channel6->CCR & (DMA_CCR_EN | dma_sources));
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_NACK, 0U));
}

TEST_F(F103MasterDmaWrite, NackWithDmaCompleteDoesNotCountPayloadBytes) {
    ASSERT_NO_FATAL_FAILURE(begin_tx());
    registers[sr1] = af | btf;
    dma_irq(DMA_ISR_TCIF6, 0U);
    EXPECT_EQ(0U, registers[cr2] & dma_requests);
    EXPECT_EQ(0U, DMA1_Channel6->CCR & (DMA_CCR_EN | dma_sources));
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_NACK, 0U));
}

TEST_F(F103MasterDmaWrite, TransferErrorWinsOverCompleteAndPreservesNeighbor) {
    ASSERT_NO_FATAL_FAILURE(begin_tx());
    dma_irq(DMA_ISR_TCIF6 | DMA_ISR_TEIF6, 0U);
    EXPECT_EQ(0U, DMA1->ISR & dma_events);
    EXPECT_EQ(0U, DMA1_Channel6->CCR & (DMA_CCR_EN | dma_sources));
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 0U));
}

TEST_F(F103MasterDmaWrite, FalseCompleteWithNonzeroCountReportsIo) {
    ASSERT_NO_FATAL_FAILURE(begin_tx());
    dma_irq(DMA_ISR_TCIF6, 1U);
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 0U));
}

TEST_F(F103MasterDmaWrite, QuietWireKeepsLoanWhileDmaVectorIsUnwithdrawn) {
    ASSERT_NO_FATAL_FAILURE(begin_tx());
    dma_irq(DMA_ISR_TCIF6, 0U);
    irq(btf);
    ASSERT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    registers[cr1] &= ~stop_bit;
    irq(0U, 0U);

    dma_vector.active = 1U;
    nx_i2c_port_service(&bus);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    dma_vector.active = 0U;
    late_pending_dma = true;
    dma_vector.pending = 1U;
    nx_i2c_port_service(&bus);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    late_pending_dma = false;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, sizeof(payload)));
}

TEST_F(F103MasterDmaWrite, TimeoutAndLocalRetirementRetainAnEnabledChannel) {
    ASSERT_NO_FATAL_FAILURE(begin_tx());
    refuse_dma_disable = true;
    now = 100U;
    nx_i2c_port_service(&bus);
    EXPECT_EQ(0U, registers[cr2] & dma_requests);
    ASSERT_NE(0U, DMA1_Channel6->CCR & DMA_CCR_EN);
    now = 1100U;
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    dma_irq(DMA_ISR_TEIF6, 1U);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_BUSY, nx_i2c_port_stop(&bus));
    refuse_dma_disable = false;
    DMA1_Channel6->CCR &= ~static_cast<uint32_t>(DMA_CCR_EN | dma_sources);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_TIMEOUT, 0U));
}

TEST_F(F103MasterDmaWrite,
       RejectsForeignMemoryReadRepeatAndTenBitBeforeArming) {
    const uint8_t foreign = 7U;
    messages[0] = nx_i2c_message_write(&foreign, 1U);
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_PERMISSION, 1U));
    messages[0] = nx_i2c_message_read(input, 1U);
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_UNSUPPORTED, 1U));
    messages[0] = nx_i2c_message_write(payload, 1U);
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_UNSUPPORTED, 2U));
    use_ten_bit_endpoint();
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_UNSUPPORTED, 1U));
}

TEST_P(F103DmaReadLengths, EotNacksLastByteAndTcWaitsForStopAndChannelVector) {
    const size_t length = GetParam();
    ASSERT_NO_FATAL_FAILURE(begin_rx(length));
    for (size_t index = 0U; index < length; ++index) {
        ASSERT_NO_FATAL_FAILURE(
            receive_byte(static_cast<uint8_t>(index), index + 1U < length));
    }
    ASSERT_EQ(0U, DMA1_Channel7->CNDTR);
    EXPECT_EQ(dma_requests, registers[cr2] & dma_requests);
    nx_i2c_port_service(&bus);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    EXPECT_EQ(0U, registers[cr1] & stop_bit);

    dma_irq(DMA_ISR_TCIF7);
    ASSERT_NE(0U, registers[cr1] & stop_bit);
    EXPECT_NE(0U, rx_disable_control & stop_bit);
    EXPECT_EQ(0U, registers[cr2] & (dma_requests | I2C_CR2_ITBUFEN));
    EXPECT_EQ(0U, DMA1_Channel7->CCR & (DMA_CCR_EN | dma_sources));
    nx_i2c_port_service(&bus);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));

    dma_rx_vector.active = 1U;
    registers[cr1] &= ~stop_bit;
    irq(0U, 0U);
    nx_i2c_port_service(&bus);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    dma_rx_vector.active = 0U;
    late_pending_dma = true;
    dma_rx_vector.pending = 1U;
    nx_i2c_port_service(&bus);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    late_pending_dma = false;
    nx_i2c_port_service(&bus);

    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, length));
    for (size_t index = 0U; index < length; ++index) {
        EXPECT_EQ(static_cast<uint8_t>(index), destination[index]);
    }
    EXPECT_EQ(guard, storage[0]);
    EXPECT_EQ(guard, destination[length]);
    expect_channel_released();
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2c_irq_close(&state, &cold));
    EXPECT_EQ(0U, dma_rx_vector.enabled);
    EXPECT_EQ(6U, dma_rx_vector.priority);
    EXPECT_EQ(RCC_AHBENR_DMA1EN, RCC->AHBENR & RCC_AHBENR_DMA1EN);
    expect_neighbor();
}

INSTANTIATE_TEST_SUITE_P(Bounds, F103DmaReadLengths,
                         testing::Values(3U, NX_I2C_BOUNDED_MAX_MESSAGE_BYTES));

TEST_F(F103MasterDmaRead, RejectsShortWriteRepeatTenBitAndExcessBeforeArming) {
    for (const size_t length :
         {1U, 2U, NX_I2C_BOUNDED_MAX_MESSAGE_BYTES + 1U}) {
        SCOPED_TRACE(length);
        messages[0] = nx_i2c_message_read(destination, length);
        ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_UNSUPPORTED));
    }
    messages[0] = nx_i2c_message_write(payload, sizeof(payload));
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_UNSUPPORTED));
    messages[0] = nx_i2c_message_read(destination, 3U);
    messages[1] = nx_i2c_message_write(payload, sizeof(payload));
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_UNSUPPORTED, 2U));
    use_ten_bit_endpoint();
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_UNSUPPORTED));
}

TEST_F(F103MasterDmaRead, RejectsReadOnlyAndOutOfRegionDestination) {
    messages[0] = nx_i2c_message_read(input, 3U);
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_PERMISSION));
    messages[0] = nx_i2c_message_read(storage, 3U);
    ASSERT_NO_FATAL_FAILURE(bound_error(NX_ERROR_PERMISSION));
}

TEST_F(F103MasterDmaRead, AddressNackWithdrawsChannelWithoutReceiving) {
    messages[0] = nx_i2c_message_read(destination, 3U);
    ASSERT_NO_FATAL_FAILURE(submit(1U, deadline));
    irq(sb);
    irq(af);
    EXPECT_EQ(0U, address_count);
    EXPECT_EQ(0U, read_count);
    EXPECT_EQ(0U, registers[cr2] & dma_requests);
    EXPECT_EQ(0U, DMA1_Channel7->CCR & (DMA_CCR_EN | dma_sources));
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_NACK, 0U));
    expect_channel_released();
    expect_neighbor();
}

TEST_F(F103MasterDmaRead, TransferErrorWinsOverComplete) {
    ASSERT_NO_FATAL_FAILURE(begin_rx());
    DMA1_Channel7->CNDTR = 0U;
    DMA1_Channel7->CCR &= ~static_cast<uint32_t>(DMA_CCR_EN);
    dma_irq(DMA_ISR_TCIF7 | DMA_ISR_TEIF7);
    EXPECT_EQ(0U, registers[cr2] & dma_requests);
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 0U));
    expect_channel_released();
}

TEST_F(F103MasterDmaRead, CompleteWithUnfinishedCountReportsIo) {
    ASSERT_NO_FATAL_FAILURE(begin_rx());
    DMA1_Channel7->CNDTR = 1U;
    dma_irq(DMA_ISR_TCIF7);
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_IO, 0U));
    expect_channel_released();
}

TEST_F(F103MasterDmaRead, CompleteAtDeadlineReportsNoFinishedMessage) {
    ASSERT_NO_FATAL_FAILURE(begin_rx());
    DMA1_Channel7->CNDTR = 0U;
    now = deadline;
    dma_irq(DMA_ISR_TCIF7);
    ASSERT_NO_FATAL_FAILURE(retire_stop());
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_TIMEOUT, 0U));
    expect_channel_released();
}

TEST_F(F103MasterDmaRead, ArbitrationLossWithTcLeavesPeerBusAlone) {
    ASSERT_NO_FATAL_FAILURE(begin_rx());
    DMA1_Channel7->CNDTR = 0U;
    registers[sr1] = arlo;
    registers[sr2] = I2C_SR2_BUSY;
    dma_irq(DMA_ISR_TCIF7);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_ARBITRATION, 0U));
    EXPECT_EQ(I2C_SR2_BUSY, registers[sr2]);
    EXPECT_EQ(0U, registers[cr1] & stop_bit);
    expect_channel_released();
}

TEST_F(F103MasterDmaRead,
       CancelRetainsLoanUntilDmaWithdrawsAndRecoverSucceeds) {
    ASSERT_NO_FATAL_FAILURE(begin_rx());
    ASSERT_NO_FATAL_FAILURE(receive_byte(0x64U, true));
    refuse_dma_disable = true;
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_cancel(&bus, &request));
    EXPECT_EQ(0U, registers[cr2] & dma_requests);
    EXPECT_EQ(0U, registers[cr1] & ack_bit);
    ASSERT_NE(0U, DMA1_Channel7->CCR & DMA_CCR_EN);
    now += 1000U;
    nx_i2c_port_service(&bus);
    ASSERT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    dma_irq(DMA_ISR_TCIF7);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_BUSY, nx_i2c_port_recover(&bus));
    refuse_dma_disable = false;
    nx_i2c_port_service(&bus);
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_CANCELLED, 0U));
    EXPECT_EQ(0x64U, destination[0]);
    expect_channel_released();
    EXPECT_EQ(NX_ERROR_IO, nx_i2c_port_recover(&bus));
    irq(0U, 0U);
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(&bus));
    EXPECT_EQ(I2C_CR1_PE, registers[cr1]);
    EXPECT_EQ(50U, registers[ccr]);
    expect_neighbor();
}
