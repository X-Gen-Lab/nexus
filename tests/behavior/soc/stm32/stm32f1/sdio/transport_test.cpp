/**
 * \file            transport_test.cpp
 * \brief           Exercise the actual F1 CPSM, PIO RX/TX and withdrawal code.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/sdio/instance.h"

#include "nexus/arch/arch.h"
#include "nexus/io/sdio_io.h"
#include "system/platform.h"
#include <array>
#include <gtest/gtest.h>
#include <vector>

RCC_TypeDef nx_sdio_rcc;
SDIO_TypeDef nx_sdio_registers;
DMA_TypeDef nx_sdio_dma;
DMA_Channel_TypeDef nx_sdio_dma_channel;
GPIO_TypeDef nx_sdio_gpio_c;
GPIO_TypeDef nx_sdio_gpio_d;

extern "C" nx_result_t
nx_stm32f1_sdio_function_read_dma_irq_prepare(nx_stm32f1_sdio_block_t* state,
                                              uint8_t priority);
extern "C" void nx_stm32f1_sdio_irq(nx_stm32f1_sdio_block_t* state);

namespace {
constexpr uint32_t ready_clock = SDIO_CLKCR_CLKEN | 20U;
constexpr unsigned words_per_sector = 128U;
constexpr uint8_t data_irq_priority = 6U;
uint32_t pending_flags;
uint32_t pending_response;
uint32_t final_data_flags;
bool wrong_index;
bool hold_command;
bool hold_data;
bool freeze_time;
bool system_live;
bool blocked_icr;
bool blocked_width;
bool blocked_dma_disable;
bool dma_transfer_error;
bool dma_card_crc;
bool deferred_function_dma;
bool remove_on_dma_disable;
bool sdio_irq_enabled;
bool sdio_irq_pending;
bool sdio_irq_active;
bool block_sdio_irq_ack;
uint32_t sdio_irq_priority;
nx_stm32f1_sdio_block_t* storage_irq_context;
bool late_storage_irq;
uint32_t* dma_target;
const uint32_t* dma_source;
unsigned bus_interface_writes;
uint8_t bus_interface_readback;
uint32_t generated_words;
uint32_t words_read;
std::vector<uint32_t> output_words;
uint32_t writer_last_command;
uint32_t send_result_flags;
unsigned fail_after_words;
uint32_t writes;
nx_time_us_t now;
constexpr uint32_t detect_pin = 1U << 13U;
constexpr uint32_t data_pin = 1U << 8U;
constexpr uint32_t rca_address = 0x45670000U;
constexpr uint32_t voltage = 0x00300000U;
constexpr uint32_t capacity_flag = 1U << 30U;
constexpr uint32_t ready_flag = 1U << 31U;
constexpr uint32_t transfer_ready = (4U << 9U) | (1U << 8U);
struct Command {
    uint32_t index;
    uint32_t arg;
    uint32_t flags;
    uint32_t response;
    uint32_t response2;
    uint32_t response3;
    uint32_t response4 = 0U;
};

Command direct_command(uint8_t function, uint32_t address, uint8_t reply,
                       uint32_t write = 0U, uint32_t error = 0U) {
    return {52U,
            (static_cast<uint32_t>(function) << 28U) | (address << 9U) | write,
            SDIO_STA_CMDREND,
            error | reply,
            0U,
            0U};
}

void expect_function_data(uint32_t control, uint32_t direction) {
    EXPECT_EQ(control & ~SDIO_DCTRL_DBLOCKSIZE,
              SDIO_DCTRL_SDIOEN | SDIO_DCTRL_DTEN | direction);
    const uint32_t block_size =
        1U << ((control & SDIO_DCTRL_DBLOCKSIZE) >> SDIO_DCTRL_DBLOCKSIZE_Pos);
    const uint32_t count = SDIO->ARG & 0x1ffU;
    if ((SDIO->ARG & (1U << 27U)) != 0U) {
        EXPECT_NE(count, 0U);
        EXPECT_EQ(SDIO->DLEN, block_size * count);
    } else {
        EXPECT_EQ(block_size, count == 0U ? 512U : count);
        EXPECT_EQ(SDIO->DLEN, block_size);
    }
}

void expect_function_result(const nx_sdio_io_request_t& request,
                            nx_result_t expected, size_t transferred) {
    nx_result_t result;
    size_t bytes;
    ASSERT_EQ(nx_request_result(&request.base, &result, &bytes), NX_SUCCESS);
    EXPECT_EQ(result, expected);
    EXPECT_EQ(bytes, transferred);
}

bool dispatch_data_irq(nx_stm32f1_sdio_block_t& block) {
    if (sdio_irq_enabled && (SDIO->STA & SDIO->MASK) != 0U)
        sdio_irq_pending = true;
    if (!sdio_irq_enabled || !sdio_irq_pending)
        return false;
    sdio_irq_pending = false;
    sdio_irq_active = true;
    nx_stm32f1_sdio_irq(&block);
    sdio_irq_active = false;
    return true;
}

void dispatch_storage_data_irq() {
    if (storage_irq_context == nullptr || (SDIO->STA & SDIO_STA_DBCKEND) == 0U)
        return;
    EXPECT_TRUE(dispatch_data_irq(*storage_irq_context));
    if (late_storage_irq)
        sdio_irq_pending = true;
}

std::vector<Command> program;
size_t command_cursor;
bool scripted;
bool lose_detect_after_status;
bool mmc_script;
std::array<uint32_t, words_per_sector> extended;
nx_time_us_t detect_clock_start;
nx_time_us_t reset_command_at;

class F1Sdio : public testing::Test {
  protected:
    nx_stm32f1_sdio_t host{};

    void SetUp() override {
        nx_sdio_rcc = {};
        nx_sdio_registers = {};
        nx_sdio_dma = {};
        nx_sdio_dma_channel = {};
        blocked_dma_disable = dma_transfer_error = deferred_function_dma =
            remove_on_dma_disable = false;
        sdio_irq_enabled = sdio_irq_pending = sdio_irq_active =
            block_sdio_irq_ack = false;
        sdio_irq_priority = 9U;
        storage_irq_context = nullptr;
        late_storage_irq = false;
        dma_card_crc = true;
        dma_target = nullptr;
        dma_source = nullptr;
        bus_interface_writes = 0U;
        bus_interface_readback = 0xc0U;
        nx_sdio_gpio_c = {};
        nx_sdio_gpio_d = {};
        GPIOC->CRH = 0x44444444U;
        GPIOC->IDR = data_pin;
        GPIOD->CRL = 0x44444444U;
        program.clear();
        command_cursor = 0U;
        scripted = lose_detect_after_status = false;
        mmc_script = false;
        extended = {};
        detect_clock_start = reset_command_at = 0U;
        RCC->AHBENR = RCC_AHBENR_DMA2EN;
        blocked_width = false;
        pending_flags = 0U;
        pending_response = 0U;
        final_data_flags = SDIO_STA_DBCKEND;
        wrong_index = hold_command = hold_data = freeze_time = blocked_icr =
            false;
        system_live = true;
        writes = generated_words = words_read = writer_last_command = 0U;
        send_result_flags = SDIO_STA_DBCKEND;
        fail_after_words = 0U;
        output_words.clear();
        now = 1U;
    }
};

TEST_F(F1Sdio, OwnsOneHostAndInvokesNoInterruptOrDma) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    EXPECT_EQ(SDIO->CLKCR, ready_clock);
    EXPECT_EQ(SDIO->MASK, 0U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    nx_stm32f1_sdio_t other{};
    const uint32_t before = writes;
    EXPECT_EQ(nx_stm32f1_sdio_open(&other, 100U), NX_ERROR_BUSY);
    EXPECT_EQ(writes, before);
    ASSERT_EQ(nx_stm32f1_sdio_close(&host, 100U), NX_SUCCESS);
    EXPECT_EQ(SDIO->POWER, 0U);
    EXPECT_EQ(SDIO->CLKCR, 0U);
    EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN);
}

TEST_F(F1Sdio, RejectsForeignControllerStateAndReleasesOnlyTheProbeGate) {
    SDIO->MASK = SDIO_MASK_CMDRENDIE;
    EXPECT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_ERROR_BUSY);
    EXPECT_EQ(SDIO->MASK, SDIO_MASK_CMDRENDIE);
    EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN);
    EXPECT_EQ(writes, 2U);
}

TEST_F(F1Sdio, SendsCommandsAndChecksIndexCrcAndOcrSeparately) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    pending_flags = SDIO_STA_CMDSENT;
    ASSERT_EQ(nx_stm32f1_sdio_command(&host, 0U, 0U, NX_STM32F1_SDIO_NONE,
                                      nullptr, 100U),
              NX_SUCCESS);
    pending_flags = SDIO_STA_CMDREND;
    pending_response = 0x1aaU;
    nx_stm32f1_sdio_reply_t reply{};
    ASSERT_EQ(nx_stm32f1_sdio_command(&host, 8U, 0x1aaU, NX_STM32F1_SDIO_SHORT,
                                      &reply, 100U),
              NX_SUCCESS);
    EXPECT_EQ(reply.words[0], 0x1aaU);
    EXPECT_EQ(SDIO->ARG, 0x1aaU);
    wrong_index = true;
    EXPECT_EQ(nx_stm32f1_sdio_command(&host, 8U, 0x1aaU, NX_STM32F1_SDIO_SHORT,
                                      &reply, 100U),
              NX_ERROR_IO);
    wrong_index = false;
    pending_flags = SDIO_STA_CCRCFAIL;
    pending_response = 0x80ff8000U;
    EXPECT_EQ(nx_stm32f1_sdio_command(&host, 8U, 0x1aaU, NX_STM32F1_SDIO_SHORT,
                                      &reply, 100U),
              NX_ERROR_IO);
    EXPECT_EQ(reply.words[0], 0x1aaU);
    ASSERT_EQ(nx_stm32f1_sdio_command(&host, 41U, 0U, NX_STM32F1_SDIO_OCR,
                                      &reply, 100U),
              NX_SUCCESS);
    EXPECT_EQ(reply.words[0], pending_response);
    pending_flags = SDIO_STA_CMDREND;
    SDIO->RESP2 = 2U;
    SDIO->RESP3 = 3U;
    SDIO->RESP4 = 4U;
    EXPECT_EQ(nx_stm32f1_sdio_command(&host, 2U, 0U, NX_STM32F1_SDIO_LONG,
                                      &reply, 100U),
              NX_SUCCESS);
    EXPECT_EQ(reply.words[3], 4U);
}

TEST_F(F1Sdio, ReceiverRequiresExactlyOneWholeSectorAndRetiresDataPath) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    generated_words = words_per_sector;
    pending_flags = SDIO_STA_CMDREND;
    uint32_t output[words_per_sector]{};
    ASSERT_EQ(nx_stm32f1_sdio_read_sector(&host, 1000U, output,
                                          words_per_sector, 500U),
              NX_SUCCESS);
    for (unsigned i = 0; i < words_per_sector; ++i)
        EXPECT_EQ(output[i], i + 1U);
    EXPECT_EQ(SDIO->ARG, 1000U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_EQ(SDIO->DCOUNT, 0U);
    EXPECT_EQ(SDIO->MASK, 0U);
    EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN | RCC_AHBENR_SDIOEN);
}

TEST_F(F1Sdio, OversizedAndShortReceiveCannotSucceed) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    pending_flags = SDIO_STA_CMDREND;
    generated_words = words_per_sector + 1U;
    uint32_t output[words_per_sector + 1U]{};
    output[words_per_sector] = 0xcafebabeU;
    EXPECT_EQ(
        nx_stm32f1_sdio_read_sector(&host, 0U, output, words_per_sector, 500U),
        NX_ERROR_IO);
    EXPECT_EQ(output[words_per_sector], 0xcafebabeU);
    EXPECT_EQ(words_read, words_per_sector);
    ASSERT_EQ(nx_stm32f1_sdio_close(&host, 800U), NX_SUCCESS);
    EXPECT_EQ(words_read, words_per_sector + 1U);
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 800U), NX_SUCCESS);
    generated_words = words_per_sector - 1U;
    EXPECT_EQ(
        nx_stm32f1_sdio_read_sector(&host, 0U, output, words_per_sector, 1100U),
        NX_ERROR_IO);
}

TEST_F(F1Sdio, FailedWithdrawalRetainsClockUntilRetry) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    hold_command = true;
    EXPECT_EQ(nx_stm32f1_sdio_command(&host, 0U, 0U, NX_STM32F1_SDIO_NONE,
                                      nullptr, 35U),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_stm32f1_sdio_close(&host, 65U), NX_ERROR_TIMEOUT);
    EXPECT_NE(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
    EXPECT_EQ(SDIO->CLKCR, ready_clock);
    EXPECT_EQ(nx_stm32f1_sdio_open(&host, 150U), NX_ERROR_STATE);
    hold_command = false;
    ASSERT_EQ(nx_stm32f1_sdio_close(&host, 150U), NX_SUCCESS);
    EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN);
}

TEST_F(F1Sdio, ADeadClockStillHasABoundedPollBudget) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    freeze_time = true;
    const uint32_t before = writes;
    EXPECT_EQ(nx_stm32f1_sdio_command(&host, 0U, 0U, NX_STM32F1_SDIO_NONE,
                                      nullptr, 1000U),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(writes, before);
}

TEST_F(F1Sdio, EndOfDataWithCrcErrorIsNotSuccess) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    pending_flags = SDIO_STA_CMDREND;
    generated_words = words_per_sector;
    final_data_flags = SDIO_STA_DCRCFAIL;
    uint32_t output[words_per_sector]{};
    EXPECT_EQ(
        nx_stm32f1_sdio_read_sector(&host, 0U, output, words_per_sector, 500U),
        NX_ERROR_IO);
    EXPECT_EQ(words_read, words_per_sector);
    EXPECT_EQ(
        nx_stm32f1_sdio_read_sector(&host, 0U, output, words_per_sector, 600U),
        NX_ERROR_STATE);
    EXPECT_EQ(nx_stm32f1_sdio_close(&host, 700U), NX_SUCCESS);
}

TEST_F(F1Sdio, CounterCompleteWithoutBlockCrcProofCannotSucceed) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    pending_flags = SDIO_STA_CMDREND;
    generated_words = words_per_sector;
    final_data_flags = 0U;
    uint32_t output[words_per_sector]{};
    EXPECT_EQ(
        nx_stm32f1_sdio_read_sector(&host, 0U, output, words_per_sector, 500U),
        NX_ERROR_TIMEOUT);
    EXPECT_EQ(words_read, words_per_sector);
    EXPECT_NE(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
    ASSERT_EQ(nx_stm32f1_sdio_close(&host, 700U), NX_SUCCESS);
}

TEST_F(F1Sdio, InvalidBufferAndUnexpectedClockWithdrawalAreSideEffectFree) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    uint32_t output[words_per_sector]{};
    const unsigned before = writes;
    EXPECT_EQ(nx_stm32f1_sdio_read_sector(&host, 0U, output,
                                          words_per_sector - 1U, 500U),
              NX_ERROR_INVALID);
    RCC->AHBENR = RCC_AHBENR_DMA2EN;
    EXPECT_EQ(
        nx_stm32f1_sdio_read_sector(&host, 0U, output, words_per_sector, 500U),
        NX_ERROR_IO);
    EXPECT_EQ(writes, before);
}

TEST_F(F1Sdio, StuckW1cStatusCannotAcknowledgeANewCommand) {
    ASSERT_EQ(nx_stm32f1_sdio_open(&host, 100U), NX_SUCCESS);
    SDIO->STA = SDIO_STA_CMDREND;
    SDIO->RESPCMD = 8U;
    SDIO->RESP1 = 0x123U;
    blocked_icr = true;
    nx_stm32f1_sdio_reply_t reply{};
    EXPECT_EQ(nx_stm32f1_sdio_command(&host, 8U, 0x1aaU, NX_STM32F1_SDIO_SHORT,
                                      &reply, 100U),
              NX_ERROR_IO);
    EXPECT_EQ(SDIO->ARG, 0U);
    EXPECT_EQ(reply.words[0], 0U);
}
class F1SdBlock : public F1Sdio {
  protected:
    nx_stm32f1_sdio_block_t block{};
    const nx_block_port_t port{&nx_stm32f1_sdio_block_ops, &block};
    const nx_block_port_t writable{&nx_stm32f1_sdio_block_write_ops, &block};
    const nx_block_port_t mmc{&nx_stm32f1_sdio_mmc_ops, &block};
    const nx_sdio_io_port_t function{&nx_stm32f1_sdio_function_ops, &block};
    const nx_sdio_io_port_t function_read{&nx_stm32f1_sdio_function_read_ops,
                                          &block};
    const nx_sdio_io_port_t function_write{&nx_stm32f1_sdio_function_write_ops,
                                           &block};
    alignas(uint32_t) uint8_t output[512]{};

    void expect_prepared() {
        EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_STOPPED);
        EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
        EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN);
        EXPECT_EQ(SDIO->CLKCR, 0U);
        EXPECT_EQ(SDIO->CMD, 0U);
        scripted = true;
    }

    void prepare(uint16_t payload_blocks = 0U) {
        const nx_result_t result =
            payload_blocks == 0U ? nx_stm32f1_sdio_block_prepare(&block)
                                 : nx_stm32f1_sdio_function_payload_prepare(
                                       &block, payload_blocks);
        ASSERT_EQ(result, NX_SUCCESS);
        expect_prepared();
    }

    void prepare_function(bool combo = false, uint16_t payload_blocks = 0U,
                          bool use_data_irq = false) {
        if (use_data_irq) {
            ASSERT_EQ(nx_stm32f1_sdio_function_read_dma_irq_prepare(
                          &block, data_irq_priority),
                      NX_SUCCESS);
            expect_prepared();
        } else {
            ASSERT_NO_FATAL_FAILURE(prepare(payload_blocks));
        }
        const uint32_t r4 = ready_flag | (1U << 28U) | voltage;
        program = {{5U, voltage, SDIO_STA_CCRCFAIL,
                    r4 | (combo ? 1U << 27U : 0U), 0U, 0U}};
        if (combo)
            return;
        program.push_back(direct_command(0U, 6U, 0U, 0x80000008U));
        program.push_back({5U, voltage, SDIO_STA_CCRCFAIL, r4, 0U, 0U});
        program.push_back({3U, 0U, SDIO_STA_CMDREND, rca_address, 0U, 0U});
        program.push_back({7U, rca_address, SDIO_STA_CMDREND, 0U, 0U, 0U});
    }

    void stop_function() {
        program.push_back(direct_command(0U, 4U, 0U, 0x88000000U));
        program.push_back(direct_command(0U, 2U, 0U, 0x88000000U));
        program.push_back(direct_command(0U, 3U, 0U));
        program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
    }

    void init_function_read(uint8_t bytes = 8U, uint16_t max_blocks = 1U) {
        init_function_payload(function_read, bytes, max_blocks);
    }

    void init_function_payload(const nx_sdio_io_port_t& selected,
                               uint16_t bytes, uint16_t max_blocks = 1U,
                               bool receive_dma = false,
                               bool use_data_irq = false) {
        ASSERT_NO_FATAL_FAILURE(enable_function_payload(
            selected, max_blocks, receive_dma, use_data_irq));
        program.push_back(direct_command(0U, 8U, 2U));
        const auto low = static_cast<uint8_t>(bytes);
        const auto high = static_cast<uint8_t>(bytes >> 8U);
        program.push_back(direct_command(0U, 0x110U, low, 0x88000000U | low));
        program.push_back(direct_command(0U, 0x111U, high, 0x88000000U | high));
        ASSERT_EQ(nx_sdio_io_block_size(&selected, 1U, bytes, 7000U),
                  NX_SUCCESS);
    }

    void enable_function_payload(const nx_sdio_io_port_t& selected,
                                 uint16_t max_blocks = 1U,
                                 bool receive_dma = false,
                                 bool use_data_irq = false) {
        ASSERT_NO_FATAL_FAILURE(
            prepare_function(false, max_blocks, use_data_irq));
        if (receive_dma && !use_data_irq) {
            ASSERT_EQ(nx_stm32f1_sdio_dma_prepare(&block.host,
                                                  NX_STM32F1_SDIO_DMA_READ),
                      NX_SUCCESS);
        }
        ASSERT_EQ(nx_sdio_io_activate(&selected, 6000U), NX_SUCCESS);
        program.push_back(direct_command(0U, 2U, 0U));
        program.push_back(direct_command(0U, 2U, 2U, 0x88000002U));
        program.push_back(direct_command(0U, 3U, 2U));
        ASSERT_EQ(nx_sdio_io_enable(&selected, 1U, true, 7000U), NX_SUCCESS);
    }

    void init_function_request(nx_sdio_io_request_t& request,
                               uint16_t bytes = 8U) {
        nx_request_initialize(&request.base);
        ASSERT_EQ(nx_request_prepare(&request.base, 7000U), NX_SUCCESS);
        request.data = output;
        request.data_bytes = sizeof(output);
        request.blocks = 1U;
        request.address = 0x1122U;
        request.unit_bytes = bytes;
        request.function = 1U;
        request.increment = true;
        request.block_mode = true;
    }

    void cmd53_read(unsigned bytes = 8U, uint32_t blocks = 1U,
                    uint32_t address = 0x1122U) {
        program.push_back({53U, 0x1c000000U | (address << 9U) | blocks,
                           SDIO_STA_CMDREND, 0U, 0U, 0U});
        generated_words = bytes / static_cast<uint32_t>(sizeof(uint32_t));
    }

    void init_multiblock_read(nx_sdio_io_request_t& request) {
        ASSERT_NO_FATAL_FAILURE(init_function_read(16U, 3U));
        ASSERT_NO_FATAL_FAILURE(init_function_request(request, 16U));
        request.blocks = 3U;
    }

    void init_function_dma_read(nx_sdio_io_request_t& request,
                                bool use_data_irq = false) {
        ASSERT_NO_FATAL_FAILURE(init_function_payload(
            function_read, sizeof(output), 1U, true, use_data_irq));
        ASSERT_NO_FATAL_FAILURE(init_function_request(request, sizeof(output)));
        dma_target = block.dma_sector;
        deferred_function_dma = true;
        output[0] = 0xa5U;
        output[sizeof(output) - 1U] = 0x5aU;
    }

    void submit_function_dma_read(nx_sdio_io_request_t& request) {
        cmd53_read(sizeof(output));
        ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
        EXPECT_EQ(SDIO->DCTRL & SDIO_DCTRL_DMAEN, SDIO_DCTRL_DMAEN);
        EXPECT_EQ(DMA2_Channel4->CNDTR, words_per_sector);
    }

    void function_dma_tc() {
        if ((SDIO->DCTRL & SDIO_DCTRL_DMAEN) == 0U ||
            (DMA2_Channel4->CCR & DMA_CCR_EN) == 0U)
            return;
        for (unsigned word = 0U; word < words_per_sector; ++word)
            dma_target[word] = 0x66332200U | word;
        DMA2_Channel4->CNDTR = 0U;
        DMA2->ISR |= DMA_ISR_TCIF4;
    }

    void function_data_end(bool crc) {
        SDIO->DCOUNT = 0U;
        SDIO->STA &= ~static_cast<uint32_t>(SDIO_STA_RXACT);
        SDIO->STA |= SDIO_STA_DATAEND;
        if (crc)
            SDIO->STA |= SDIO_STA_DBCKEND;
    }

    bool deliver_data_irq() {
        return dispatch_data_irq(block);
    }

    void expect_function_dma_withdrawn() {
        EXPECT_EQ(DMA2_Channel4->CCR | DMA2_Channel4->CPAR |
                      DMA2_Channel4->CMAR | DMA2_Channel4->CNDTR | SDIO->DCTRL,
                  0U);
    }

    void expect_function_dma_data() {
        for (unsigned word = 0U; word < words_per_sector; ++word) {
            EXPECT_EQ(output[4U * word], word);
            EXPECT_EQ(output[4U * word + 1U], 0x22U);
            EXPECT_EQ(output[4U * word + 2U], 0x33U);
            EXPECT_EQ(output[4U * word + 3U], 0x66U);
        }
    }

    void cmd53_write(uint32_t r5 = 0U, uint32_t flags = SDIO_STA_CMDREND) {
        program.push_back(
            {53U, 0x9c000000U | (0x1122U << 9U) | 1U, flags, r5, 0U, 0U});
    }

    void abort_function_read() {
        program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
        program.push_back(direct_command(0U, 3U, 2U));
    }

    void init(uint32_t echo = 0x1AAU,
              uint32_t ocr = ready_flag | capacity_flag | voltage,
              uint32_t csd = 0x40000000U) {
        program = {
            {0U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U},
            {8U, 0x1AAU, SDIO_STA_CMDREND, echo, 0U, 0U},
            {55U, 0U, SDIO_STA_CMDREND, 1U << 5U, 0U, 0U},
            {41U, capacity_flag | voltage, SDIO_STA_CCRCFAIL, 0U, 0U, 0U},
            {55U, 0U, SDIO_STA_CMDREND, 1U << 5U, 0U, 0U},
            {41U, capacity_flag | voltage, SDIO_STA_CCRCFAIL, ocr, 0U, 0U},
            {2U, 0U, SDIO_STA_CMDREND, 0x01ee0000U, 0U, 0U},
            {3U, 0U, SDIO_STA_CMDREND, rca_address, 0U, 0U},
            {9U, rca_address, SDIO_STA_CMDREND, csd, 0x00090001U, 0x23450000U},
            {7U, rca_address, SDIO_STA_CMDREND, 0U, 0U, 0U},
            {13U, rca_address, SDIO_STA_CMDREND, transfer_ready, 0U, 0U}};
    }

    void read_commands(uint32_t lba, uint32_t status = transfer_ready) {
        program.push_back({17U, lba, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
        program.push_back({13U, rca_address, SDIO_STA_CMDREND, status, 0U, 0U});
        generated_words = words_per_sector;
    }

    void prepare_mmc() {
        ASSERT_EQ(nx_stm32f1_sdio_block_prepare(&block), NX_SUCCESS);
        scripted = mmc_script = true;
        generated_words = words_per_sector;
        program = {{0U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U},
                   {1U, capacity_flag | voltage, SDIO_STA_CCRCFAIL,
                    capacity_flag | voltage, 0U, 0U},
                   {1U, capacity_flag | voltage, SDIO_STA_CCRCFAIL,
                    ready_flag | capacity_flag | voltage, 0U, 0U},
                   {2U, 0U, SDIO_STA_CMDREND, 0U, 0U, 0U},
                   {3U, 1U << 16U, SDIO_STA_CMDREND, 0U, 0U, 0U},
                   {9U, 1U << 16U, SDIO_STA_CMDREND, (3U << 30U) | (4U << 26U),
                    9U << 16U, 0U},
                   {7U, 1U << 16U, SDIO_STA_CMDREND, 0U, 0U, 0U},
                   {13U, 1U << 16U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U},
                   {8U, 0U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U},
                   {13U, 1U << 16U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U}};
        extended[192U / 4U] = 7U;
        extended[212U / 4U] = 7405568U;
    }

    void stop_mmc_commands() {
        program.push_back(
            {13U, 1U << 16U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
        program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
        program.push_back({13U, 1U << 16U, SDIO_STA_CMDREND,
                           (3U << 9U) | (1U << 8U), 0U, 0U});
    }

    void init_wide() {
        ASSERT_EQ(nx_stm32f1_sdio_block_prepare_four_bit(&block), NX_SUCCESS);
        scripted = true;
        init();
        program[8].response2 = 9U << 16U;
        program[8].response3 = 0x1fff0000U;
    }

    void init_dma(bool irq = false) {
        RCC->AHBENR = 0U;
        const nx_result_t prepared =
            irq ? nx_stm32f1_sdio_block_prepare_four_bit_dma_irq(
                      &block, data_irq_priority)
                : nx_stm32f1_sdio_block_prepare_four_bit_dma(&block);
        ASSERT_EQ(prepared, NX_SUCCESS);
        EXPECT_NE(RCC->AHBENR & RCC_AHBENR_DMA2EN, 0U);
        scripted = true;
        dma_target = block.dma_sector;
        init();
        program[8].response2 = 9U << 16U;
        program[8].response3 = 0x1fff0000U;
        width_command(true);
        ready_command(transfer_ready);
        ASSERT_EQ(nx_block_port_activate(&port, 5000U), NX_SUCCESS);
    }

    void init_dma_irq(bool dispatch_irq = true) {
        ASSERT_NO_FATAL_FAILURE(init_dma(true));
        EXPECT_EQ(sdio_irq_priority, data_irq_priority);
        if (dispatch_irq)
            storage_irq_context = &block;
    }

    void stop_dma_commands() {
        ready_command(transfer_ready);
        width_command(false);
        program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
        ready_command((3U << 9U) | (1U << 8U));
    }

    void width_command(bool wide, uint32_t flags = SDIO_STA_CMDREND) {
        program.push_back(
            {55U, rca_address, SDIO_STA_CMDREND, 1U << 5U, 0U, 0U});
        program.push_back({6U, wide ? 2U : 0U, flags, transfer_ready, 0U, 0U});
    }

    void init_write(uint32_t wp = 0U, bool wide = false) {
        ASSERT_EQ(wide ? nx_stm32f1_sdio_block_prepare_four_bit_write(&block)
                       : nx_stm32f1_sdio_block_prepare_write(&block),
                  NX_SUCCESS);
        activate_write(wp, wide);
    }

    void init_dma_write(bool irq = false) {
        RCC->AHBENR = 0U;
        const nx_result_t prepared =
            irq ? nx_stm32f1_sdio_block_prepare_four_bit_dma_irq_write(
                      &block, data_irq_priority)
                : nx_stm32f1_sdio_block_prepare_four_bit_dma_write(&block);
        ASSERT_EQ(prepared, NX_SUCCESS);
        ASSERT_NE(RCC->AHBENR & RCC_AHBENR_DMA2EN, 0U);
        dma_source = block.dma_sector;
        activate_write(0U, true);
    }

    void activate_write(uint32_t wp, bool wide) {
        scripted = true;
        init();
        /* SDHC C_SIZE=0x1fff, CCC class 4 and WRITE_BL_LEN=9. */
        program[8].response2 = (1U << 24U) | (9U << 16U);
        program[8].response3 = 0x1fff0000U;
        program[8].response4 = (9U << 22U) | wp;
        if (wide) {
            width_command(true);
            ready_command(transfer_ready);
        }
        ASSERT_EQ(nx_block_port_activate(&writable, 5000U), NX_SUCCESS);
    }

    void write_command(uint32_t lba, uint32_t status = transfer_ready) {
        program.push_back({24U, lba, SDIO_STA_CMDREND, status, 0U, 0U});
    }

    void ready_command(uint32_t status) {
        program.push_back({13U, rca_address, SDIO_STA_CMDREND, status, 0U, 0U});
    }

    void stop_commands() {
        program.push_back(
            {13U, rca_address, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
        program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
        program.push_back({13U, rca_address, SDIO_STA_CMDREND,
                           (3U << 9U) | (1U << 8U), 0U, 0U});
    }
};

TEST_F(F1SdBlock, NegotiatesV2AndReturnsOneConfirmedReadOnlySector) {
    prepare();
    init();
    ASSERT_EQ(nx_block_port_activate(&port, 5000U), NX_SUCCESS);
    EXPECT_GE(reset_command_at - detect_clock_start, 2001U);
    ASSERT_NE(nx_block_port_geometry(&port), nullptr);
    const nx_block_geometry_t* shape = nx_block_port_geometry(&port);
    EXPECT_EQ(shape->block_count, (0x12345ULL + 1ULL) * 1024ULL);
    EXPECT_EQ(shape->block_bytes, 512U);
    EXPECT_EQ(shape->buffer_alignment, 4U);
    EXPECT_FALSE(shape->writable);
    const unsigned before = writes;
    EXPECT_EQ(nx_block_port_read(&port, shape->block_count, output,
                                 sizeof(output), 1U, 6000U)
                  .result,
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_block_port_read(&port, 0U, output, sizeof(output), 2U, 6000U).result,
        NX_ERROR_INVALID);
    EXPECT_EQ(nx_block_port_write(&port, 0U, output, sizeof(output), 1U, 6000U)
                  .result,
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(writes, before);

    read_commands(19U);
    const auto result =
        nx_block_port_read(&port, 19U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(result.result, NX_SUCCESS);
    EXPECT_EQ(result.completed_blocks, 1U);
    EXPECT_EQ(output[0], 1U);
    EXPECT_EQ(output[4], 2U);
    EXPECT_EQ(output[508], 128U);
    EXPECT_EQ(SDIO->MASK, 0U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_EQ(GPIOD->CRL & 0xf00U, 0xa00U);
    EXPECT_EQ(GPIOC->CRH & 0x00ff000fU, 0x004a000aU);

    stop_commands();
    ASSERT_EQ(nx_block_port_stop(&port, 9000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(SDIO->CLKCR | SDIO->POWER, 0U);
    EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN);
    ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(GPIOD->CRL, 0x44444444U);
    EXPECT_EQ(GPIOC->CRH, 0x44444444U);
    EXPECT_EQ(RCC->APB2ENR, 0U);
}

TEST_F(F1SdBlock, MmcUsesOwnIdentificationAndExposesOnlyUserSectorReads) {
    ASSERT_NO_FATAL_FAILURE(prepare_mmc());
    ASSERT_EQ(nx_block_port_activate(&mmc, 6000U), NX_SUCCESS);
    const auto* info = nx_block_port_geometry(&mmc);
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->block_count, 7405568U);
    EXPECT_EQ(info->block_bytes, sizeof(output));
    EXPECT_FALSE(info->writable);

    const uint32_t before = writes;
    const auto denied =
        nx_block_port_write(&mmc, 53U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(denied.result, NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(denied.completed_blocks, 0U);
    EXPECT_EQ(writes, before);
    program.push_back({17U, 53U, SDIO_STA_CMDREND, 0U, 0U, 0U});
    program.push_back(
        {13U, 1U << 16U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
    const auto result =
        nx_block_port_read(&mmc, 53U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(result.result, NX_SUCCESS);
    EXPECT_EQ(result.completed_blocks, 1U);
    ASSERT_EQ(words_read, words_per_sector);
    stop_mmc_commands();
    EXPECT_EQ(nx_block_port_stop(&mmc, 8000U), NX_SUCCESS);
    EXPECT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(GPIOD->CRL, 0x44444444U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, MmcRejectsNonUserAreaAndKeepsCardReceiptForStop) {
    ASSERT_NO_FATAL_FAILURE(prepare_mmc());
    extended[179U / 4U] = 1U << 24U;
    program.pop_back();
    EXPECT_EQ(nx_block_port_activate(&mmc, 6000U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_block_port_geometry(&mmc), nullptr);
    EXPECT_EQ(nx_block_port_state(&mmc), NX_BLOCK_UNCERTAIN);
    stop_mmc_commands();
    EXPECT_EQ(nx_block_port_stop(&mmc, 8000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, MmcDoesNotFallBackToByteAddressedMedia) {
    ASSERT_NO_FATAL_FAILURE(prepare_mmc());
    program.resize(3U);
    program.back().response = ready_flag | voltage;
    EXPECT_EQ(nx_block_port_activate(&mmc, 6000U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_block_port_geometry(&mmc), nullptr);
    EXPECT_EQ(nx_block_port_stop(&mmc, 8000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionControlUsesCmd52AndNoDataPath) {
    ASSERT_NO_FATAL_FAILURE(prepare_function());
    ASSERT_EQ(nx_sdio_io_activate(&function, 6000U), NX_SUCCESS);
    const unsigned online = writes;
    nx_sdio_io_limits_t limits{};
    nx_sdio_io_request_t request{};
    EXPECT_EQ(nx_sdio_io_limits(&function, &limits), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_sdio_io_submit(&function, &request), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_sdio_io_write_byte(&function, 0U, 6U, 8U, 6500U),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_sdio_io_write_byte(&function, 1U, 0x12345U, 7U, 6500U),
              NX_ERROR_STATE);
    EXPECT_EQ(writes, online);

    program.push_back(direct_command(0U, 2U, 0U));
    program.push_back(direct_command(0U, 2U, 2U, 0x88000002U));
    program.push_back(direct_command(0U, 3U, 0U));
    program.push_back(direct_command(0U, 3U, 2U));
    ASSERT_EQ(nx_sdio_io_enable(&function, 1U, true, 7000U), NX_SUCCESS);
    program.push_back(direct_command(0U, 2U, 2U));
    program.push_back(direct_command(0U, 4U, 0U));
    program.push_back(direct_command(0U, 9U, 0x12U));
    program.push_back(direct_command(0U, 10U, 0x34U));
    program.push_back(direct_command(0U, 11U, 0x01U));
    program.push_back(direct_command(0U, 0x100U, 0x0fU));
    program.push_back(direct_command(0U, 0x101U, 0x03U));
    program.push_back(direct_command(0U, 0x109U, 0x56U));
    program.push_back(direct_command(0U, 0x10aU, 0x78U));
    program.push_back(direct_command(0U, 0x10bU, 0x01U));
    nx_sdio_io_info_t info{};
    ASSERT_EQ(nx_sdio_io_inspect(&function, &info, 7000U), NX_SUCCESS);
    EXPECT_EQ(info.function_count, 1U);
    EXPECT_EQ(info.enabled_functions, 2U);
    EXPECT_EQ(info.common_cis_address, 0x13412U);
    EXPECT_EQ(info.functions[0].interface_code, 3U);
    EXPECT_EQ(info.functions[0].cis_address, 0x17856U);
    EXPECT_EQ(info.functions[0].block_bytes, 0U);
    program.push_back(direct_command(1U, 0x12345U, 0x23U));
    uint8_t byte = 0U;
    ASSERT_EQ(nx_sdio_io_read_byte(&function, 1U, 0x12345U, &byte, 7000U),
              NX_SUCCESS);
    EXPECT_EQ(byte, 0x23U);
    program.push_back(direct_command(1U, 0x12345U, 0U, 0x80000023U));
    ASSERT_EQ(nx_sdio_io_write_byte(&function, 1U, 0x12345U, byte, 7000U),
              NX_SUCCESS);
    program.push_back(direct_command(0U, 5U, 0xfeU));
    ASSERT_EQ(nx_sdio_io_pending(&function, &byte, 7000U), NX_SUCCESS);
    EXPECT_EQ(byte, 2U);
    EXPECT_EQ(SDIO->DCTRL | SDIO->MASK | DMA2_Channel4->CCR, 0U);

    stop_function();
    EXPECT_EQ(nx_sdio_io_stop(&function, 8000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->CLKCR, 0U);
}

TEST_F(F1SdBlock, SdioFunctionRejectsComboBeforeChangingItsCard) {
    ASSERT_NO_FATAL_FAILURE(prepare_function(true));
    EXPECT_EQ(nx_sdio_io_activate(&function, 6000U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_sdio_io_stop(&function, 7000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->DCTRL | SDIO->CLKCR, 0U);
}

TEST_F(F1SdBlock, SdioFunctionR5ErrorPreservesOutputAndStopMayRetry) {
    ASSERT_NO_FATAL_FAILURE(prepare_function());
    ASSERT_EQ(nx_sdio_io_activate(&function, 6000U), NX_SUCCESS);
    program.push_back(direct_command(0U, 5U, 0xaaU, 0U, 1U << 8U));
    uint8_t byte = 0x42U;
    EXPECT_EQ(nx_sdio_io_read_byte(&function, 0U, 5U, &byte, 7000U),
              NX_ERROR_IO);
    EXPECT_EQ(byte, 0x42U);
    program.push_back(direct_command(0U, 4U, 0U, 0x88000000U, 1U << 11U));
    EXPECT_EQ(nx_sdio_io_stop(&function, 8000U), NX_ERROR_IO);
    EXPECT_NE(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
    stop_function();
    EXPECT_EQ(nx_stm32f1_sdio_function_close(&block), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
    EXPECT_EQ(RCC->APB2ENR, 0U);
}

TEST_F(F1SdBlock, SdioFunctionReadKeepsBorrowUntilCrcAndControllerWithdrawal) {
    ASSERT_NO_FATAL_FAILURE(init_function_read());
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    nx_sdio_io_limits_t limits{};
    ASSERT_EQ(nx_sdio_io_limits(&function_read, &limits), NX_SUCCESS);
    EXPECT_EQ(limits.max_blocks, 1U);
    EXPECT_EQ(limits.max_block_bytes, 512U);
    EXPECT_EQ(limits.unit_bytes_multiple, 4U);
    EXPECT_TRUE(limits.power_of_two_block_bytes);
    EXPECT_TRUE(limits.power_of_two_byte_bytes);

    const unsigned before = writes;
    request.write = true;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request),
              NX_ERROR_UNSUPPORTED);
    request.write = false;
    request.unit_bytes = 6U;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_INVALID);
    request.unit_bytes = 12U;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_INVALID);
    request.unit_bytes = 8U;
    request.blocks = 2U;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(writes, before);

    request.blocks = 1U;
    cmd53_read();
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(words_read, 0U);
    EXPECT_EQ(nx_sdio_io_stop(&function_read, 7500U), NX_ERROR_BUSY);
    nx_sdio_io_service(&function_read);
    nx_result_t result;
    size_t bytes;
    ASSERT_EQ(nx_request_result(&request.base, &result, &bytes), NX_SUCCESS);
    EXPECT_EQ(result, NX_SUCCESS);
    EXPECT_EQ(bytes, 8U);
    EXPECT_EQ(output[0], 1U);
    EXPECT_EQ(output[4], 2U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    stop_function();
    EXPECT_EQ(nx_sdio_io_stop(&function_read, 8000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionCancelQuarantinesUntilExactAbortIsConfirmed) {
    ASSERT_NO_FATAL_FAILURE(init_function_read());
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    cmd53_read();
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    ASSERT_EQ(nx_sdio_io_cancel(&function_read, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U, 1U << 11U));
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(words_read, 2U);
    EXPECT_EQ(output[0], 0U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_EQ(nx_sdio_io_stop(&function_read, 8000U), NX_ERROR_BUSY);
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
    program.push_back(direct_command(0U, 3U, 2U));
    nx_sdio_io_service(&function_read);
    nx_result_t result;
    size_t bytes;
    ASSERT_EQ(nx_request_result(&request.base, &result, &bytes), NX_SUCCESS);
    EXPECT_EQ(result, NX_ERROR_CANCELLED);
    EXPECT_EQ(bytes, 0U);
    stop_function();
    EXPECT_EQ(nx_sdio_io_stop(&function_read, 9000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionDataCountWithoutBlockCrcCannotSettleSuccess) {
    ASSERT_NO_FATAL_FAILURE(init_function_read());
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    cmd53_read();
    final_data_flags = 0U;
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(words_read, 2U);
    EXPECT_EQ(SDIO->DCOUNT, 0U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    now = 7000U;
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
    program.push_back(direct_command(0U, 3U, 2U));
    nx_sdio_io_service(&function_read);
    nx_result_t result;
    size_t bytes;
    ASSERT_EQ(nx_request_result(&request.base, &result, &bytes), NX_SUCCESS);
    EXPECT_EQ(result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(bytes, 0U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionReadServiceConsumesOnlyEightWordsPerCall) {
    ASSERT_NO_FATAL_FAILURE(init_function_read(64U));
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request, 64U));
    cmd53_read(64U);
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(words_read, 8U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(words_read, 16U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    nx_sdio_io_service(&function_read);
    nx_result_t result;
    size_t bytes;
    ASSERT_EQ(nx_request_result(&request.base, &result, &bytes), NX_SUCCESS);
    EXPECT_EQ(result, NX_SUCCESS);
    EXPECT_EQ(bytes, 64U);
}

TEST_F(F1SdBlock, SdioFunctionWriteBatchesFifoThenWaitsForCrcAndIdleDataLine) {
    ASSERT_NO_FATAL_FAILURE(init_function_payload(function_write, 32U));
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request, 32U));
    request.write = true;
    output[0] = 0x11U;
    output[28] = 0x22U;
    cmd53_write();
    send_result_flags = 0U;
    ASSERT_EQ(nx_sdio_io_submit(&function_write, &request), NX_SUCCESS);
    ASSERT_EQ(output_words.size(), 8U);
    EXPECT_EQ(output_words.front(), 0x11U);
    EXPECT_EQ(output_words.back(), 0x22U);
    EXPECT_FALSE(nx_arch_irq_is_masked());
    EXPECT_EQ(DMA2_Channel4->CCR | SDIO->MASK, 0U);
    nx_sdio_io_service(&function_write);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    SDIO->STA |= SDIO_STA_DBCKEND;
    GPIOC->IDR &= ~data_pin;
    nx_sdio_io_service(&function_write);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    GPIOC->IDR |= data_pin;
    nx_sdio_io_service(&function_write);
    nx_result_t result;
    size_t transferred;
    ASSERT_EQ(nx_request_result(&request.base, &result, &transferred),
              NX_SUCCESS);
    EXPECT_EQ(result, NX_SUCCESS);
    EXPECT_EQ(transferred, 32U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionWriteRejectsWrongDirectionAndOversizeBeforeMmio) {
    ASSERT_NO_FATAL_FAILURE(init_function_payload(function_write, 8U));
    nx_sdio_io_limits_t limits{};
    ASSERT_EQ(nx_sdio_io_limits(&function_write, &limits), NX_SUCCESS);
    EXPECT_EQ(limits.max_block_bytes, 32U);
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    const unsigned before = writes;
    EXPECT_EQ(nx_sdio_io_submit(&function_write, &request),
              NX_ERROR_UNSUPPORTED);
    request.write = true;
    request.unit_bytes = 64U;
    EXPECT_EQ(nx_sdio_io_submit(&function_write, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_sdio_io_block_size(&function_write, 1U, 64U, 7000U),
              NX_ERROR_INVALID);
    request.unit_bytes = 8U;
    GPIOC->IDR &= ~data_pin;
    EXPECT_EQ(nx_sdio_io_submit(&function_write, &request), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(writes, before);
}

TEST_F(F1SdBlock, SdioFunctionWriteR5FaultNeverStartsDataAndKeepsAbortReceipt) {
    ASSERT_NO_FATAL_FAILURE(init_function_payload(function_write, 8U));
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    request.write = true;
    cmd53_write(1U << 11U);
    ASSERT_EQ(nx_sdio_io_submit(&function_write, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    EXPECT_TRUE(output_words.empty());
    EXPECT_EQ(SDIO->DCTRL, 0U);
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
    program.push_back(direct_command(0U, 3U, 2U));
    nx_sdio_io_service(&function_write);
    nx_result_t result;
    size_t transferred;
    ASSERT_EQ(nx_request_result(&request.base, &result, &transferred),
              NX_SUCCESS);
    EXPECT_EQ(result, NX_ERROR_IO);
    EXPECT_EQ(transferred, 0U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock,
       SdioFunctionWriteCancelDoesNotReplayAndQuarantinesFailedAbort) {
    ASSERT_NO_FATAL_FAILURE(init_function_payload(function_write, 8U));
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    request.write = true;
    cmd53_write();
    send_result_flags = 0U;
    ASSERT_EQ(nx_sdio_io_submit(&function_write, &request), NX_SUCCESS);
    EXPECT_EQ(output_words.size(), 2U);
    ASSERT_EQ(nx_sdio_io_cancel(&function_write, &request), NX_SUCCESS);
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U, 1U << 11U));
    nx_sdio_io_service(&function_write);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_sdio_io_stop(&function_write, 8000U), NX_ERROR_BUSY);
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
    program.push_back(direct_command(0U, 3U, 2U));
    nx_sdio_io_service(&function_write);
    nx_result_t result;
    size_t transferred;
    ASSERT_EQ(nx_request_result(&request.base, &result, &transferred),
              NX_SUCCESS);
    EXPECT_EQ(result, NX_ERROR_CANCELLED);
    EXPECT_EQ(transferred, 0U);
    EXPECT_EQ(output_words.size(), 2U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionByteRead512EncodesZeroCountWithoutFbrSetup) {
    ASSERT_NO_FATAL_FAILURE(enable_function_payload(function_read));
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request, 512U));
    const unsigned before = writes;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_STATE);
    request.block_mode = false;
    request.unit_bytes = 12U;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_INVALID);
    request.unit_bytes = 512U;
    request.address = 0x1ff01U;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(writes, before);

    request.address = 0x1fe00U;
    program.push_back(
        {53U, 0x14000000U | (0x1fe00U << 9U), SDIO_STA_CMDREND, 0U, 0U, 0U});
    generated_words = words_per_sector;
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    EXPECT_EQ(SDIO->DLEN, sizeof(output));
    EXPECT_EQ(SDIO->DCTRL & SDIO_DCTRL_DTMODE, 0U);
    for (unsigned step = 0U; step < 17U; ++step)
        nx_sdio_io_service(&function_read);

    nx_result_t result;
    size_t transferred;
    ASSERT_EQ(nx_request_result(&request.base, &result, &transferred),
              NX_SUCCESS);
    EXPECT_EQ(result, NX_SUCCESS);
    EXPECT_EQ(transferred, sizeof(output));
    EXPECT_EQ(output[0], 1U);
    EXPECT_EQ(output[508], words_per_sector);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->DCTRL, 0U);
}

TEST_F(F1SdBlock, SdioFunctionByteWriteUsesExactCountAtFixedAddress) {
    ASSERT_NO_FATAL_FAILURE(enable_function_payload(function_write));
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request, 8U));
    request.write = true;
    request.block_mode = false;
    request.increment = false;
    request.address = 0x1ffffU;
    output[0] = 0x4aU;
    output[4] = 0x9bU;
    program.push_back({53U, 0x90000000U | (0x1ffffU << 9U) | 8U,
                       SDIO_STA_CMDREND, 0U, 0U, 0U});
    ASSERT_EQ(nx_sdio_io_submit(&function_write, &request), NX_SUCCESS);
    ASSERT_EQ(output_words.size(), 2U);
    EXPECT_EQ(output_words.front(), 0x4aU);
    EXPECT_EQ(output_words.back(), 0x9bU);
    EXPECT_EQ(SDIO->DCTRL & SDIO_DCTRL_DTMODE, 0U);
    nx_sdio_io_service(&function_write);

    nx_result_t result;
    size_t transferred;
    ASSERT_EQ(nx_request_result(&request.base, &result, &transferred),
              NX_SUCCESS);
    EXPECT_EQ(result, NX_SUCCESS);
    EXPECT_EQ(transferred, 8U);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->DCTRL, 0U);
}

TEST_F(F1SdBlock, SdioFunctionMultiblockReadWaitsForTheFinalBlock) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_multiblock_read(request));
    request.address = 0x1ffd0U;
    output[48] = 0xa5U;
    cmd53_read(48U, 3U, 0x1ffd0U);
    hold_data = true;
    final_data_flags = 0U;
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    EXPECT_EQ(SDIO->DLEN, 48U);
    EXPECT_EQ(SDIO->DCTRL & SDIO_DCTRL_DBLOCKSIZE,
              4U << SDIO_DCTRL_DBLOCKSIZE_Pos);

    nx_sdio_io_service(&function_read);
    EXPECT_EQ(words_read, 8U);
    SDIO->STA |= SDIO_STA_DBCKEND;
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(words_read, 12U);
    EXPECT_EQ(SDIO->DCOUNT, 0U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(nx_sdio_io_stop(&function_read, 8000U), NX_ERROR_BUSY);

    hold_data = false;
    SDIO->STA &= ~static_cast<uint32_t>(SDIO_STA_RXACT);
    SDIO->STA |= SDIO_STA_DBCKEND;
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_SUCCESS, 48U);
    EXPECT_EQ(output[0], 1U);
    EXPECT_EQ(output[44], 12U);
    EXPECT_EQ(output[48], 0xa5U);
    EXPECT_EQ(SDIO->DCTRL | SDIO->MASK | DMA2_Channel4->CCR, 0U);

    stop_function();
    EXPECT_EQ(nx_stm32f1_sdio_function_close(&block), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
    EXPECT_EQ(RCC->APB2ENR, 0U);
}

TEST_F(F1SdBlock, SdioFunctionMultiblockRejectsInvalidCountsAndSpans) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_multiblock_read(request));
    std::array<uint32_t, 512U * 4U> buffer{};
    request.data = buffer.data();
    request.data_bytes = sizeof(buffer);
    const unsigned before = writes;
    for (const uint32_t blocks : {0U, 512U, UINT32_MAX}) {
        request.blocks = blocks;
        EXPECT_EQ(nx_sdio_io_submit(&function_read, &request),
                  NX_ERROR_INVALID);
    }
    request.blocks = 3U;
    request.address = 0x1ffd1U;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_INVALID);
    request.address = 0x1122U;
    request.data_bytes = 47U;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_INVALID);
    request.data_bytes = sizeof(buffer);
    request.unit_bytes = 8U;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_STATE);
    request.unit_bytes = 16U;
    request.block_mode = false;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(writes, before);
}

TEST_F(F1SdBlock, SdioFunctionMultiblockRequiresTheCardBlockSize) {
    ASSERT_NO_FATAL_FAILURE(enable_function_payload(function_read, 2U));
    program.push_back(direct_command(0U, 8U, 0U));
    EXPECT_EQ(nx_sdio_io_block_size(&function_read, 1U, 8U, 7000U),
              NX_ERROR_UNSUPPORTED);

    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    request.blocks = 2U;
    const unsigned before = writes;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_STATE);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(writes, before);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionMaximumBlockCountNeverEncodesZero) {
    ASSERT_NO_FATAL_FAILURE(init_function_read(4U, 511U));
    nx_sdio_io_limits_t limits{};
    ASSERT_EQ(nx_sdio_io_limits(&function_read, &limits), NX_SUCCESS);
    EXPECT_EQ(limits.max_blocks, 511U);
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request, 4U));
    std::array<uint32_t, 511U> buffer{};
    request.data = buffer.data();
    request.data_bytes = sizeof(buffer);
    request.blocks = 511U;
    request.increment = false;
    request.address = 0x1ffffU;
    program.push_back({53U, 0x18000000U | (0x1ffffU << 9U) | 511U,
                       SDIO_STA_CMDREND, 0U, 0U, 0U});
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    EXPECT_EQ(SDIO->DLEN, sizeof(buffer));
    EXPECT_EQ(SDIO->DCTRL & SDIO_DCTRL_DBLOCKSIZE,
              2U << SDIO_DCTRL_DBLOCKSIZE_Pos);
    ASSERT_EQ(nx_sdio_io_cancel(&function_read, &request), NX_SUCCESS);
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
    program.push_back(direct_command(0U, 3U, 2U));
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionMultiblockCrcFailureDrainsBeforeSettlement) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_multiblock_read(request));
    cmd53_read(48U, 3U);
    final_data_flags = SDIO_STA_DCRCFAIL;
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    nx_sdio_io_service(&function_read);
    SDIO->STA |= SDIO_STA_DBCKEND;
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U, 1U << 11U));
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(SDIO->DCOUNT, 0U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_sdio_io_stop(&function_read, 8000U), NX_ERROR_BUSY);

    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
    program.push_back(direct_command(0U, 3U, 2U));
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_IO, 0U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionMultiblockDeadlineAbortsWithoutReplay) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_multiblock_read(request));
    cmd53_read(48U, 3U);
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(words_read, 8U);
    now = request.base.deadline;
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
    program.push_back(direct_command(0U, 3U, 2U));
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_TIMEOUT, 0U);
    EXPECT_EQ(output[32], 0U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionMultiblockRemovalRetiresTheOriginalCard) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_multiblock_read(request));
    cmd53_read(48U, 3U);
    ASSERT_EQ(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    nx_sdio_io_service(&function_read);
    GPIOC->IDR |= detect_pin;
    SDIO->STA |= SDIO_STA_DBCKEND;
    blocked_icr = true;
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);

    GPIOC->IDR &= ~detect_pin;
    blocked_icr = false;
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_IO, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_stm32f1_sdio_function_close(&block), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
}

TEST_F(F1SdBlock, SdioFunctionMultiblockWriteFitsOneMaskedFifoBatch) {
    ASSERT_NO_FATAL_FAILURE(init_function_payload(function_write, 8U, 8U));
    nx_sdio_io_limits_t limits{};
    ASSERT_EQ(nx_sdio_io_limits(&function_write, &limits), NX_SUCCESS);
    EXPECT_EQ(limits.max_blocks, 8U);

    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    request.write = true;
    request.blocks = 5U;
    const unsigned before = writes;
    EXPECT_EQ(nx_sdio_io_submit(&function_write, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(writes, before);

    request.blocks = 3U;
    request.increment = false;
    request.address = 0x1ffffU;
    for (uint8_t word = 0U; word < 6U; ++word)
        output[word * 4U] = static_cast<uint8_t>(word + 1U);
    program.push_back({53U, 0x98000000U | (0x1ffffU << 9U) | 3U,
                       SDIO_STA_CMDREND, 0U, 0U, 0U});
    send_result_flags = 0U;
    ASSERT_EQ(nx_sdio_io_submit(&function_write, &request), NX_SUCCESS);
    EXPECT_EQ(SDIO->DLEN, 24U);
    EXPECT_EQ(SDIO->DCTRL & SDIO_DCTRL_DBLOCKSIZE,
              3U << SDIO_DCTRL_DBLOCKSIZE_Pos);
    EXPECT_EQ(output_words, (std::vector<uint32_t>{1U, 2U, 3U, 4U, 5U, 6U}));
    EXPECT_FALSE(nx_arch_irq_is_masked());
    nx_sdio_io_service(&function_write);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);

    SDIO->STA |= SDIO_STA_DBCKEND;
    GPIOC->IDR &= ~data_pin;
    nx_sdio_io_service(&function_write);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);

    GPIOC->IDR |= data_pin;
    nx_sdio_io_service(&function_write);
    expect_function_result(request, NX_SUCCESS, 24U);
    EXPECT_EQ(SDIO->DCTRL | SDIO->MASK | DMA2_Channel4->CCR, 0U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionWriteCancelWaitsForTheActiveBlock) {
    ASSERT_NO_FATAL_FAILURE(init_function_payload(function_write, 8U, 3U));
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_request(request));
    request.write = true;
    request.blocks = 3U;
    program.push_back({53U, 0x9c000000U | (0x1122U << 9U) | 3U,
                       SDIO_STA_CMDREND, 0U, 0U, 0U});
    ASSERT_EQ(nx_sdio_io_submit(&function_write, &request), NX_SUCCESS);
    SDIO->STA = SDIO_STA_DBCKEND | SDIO_STA_TXACT | SDIO_STA_TXDAVL;
    SDIO->DCOUNT = 4U;
    ASSERT_EQ(nx_sdio_io_cancel(&function_write, &request), NX_SUCCESS);
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U));
    program.push_back(direct_command(0U, 3U, 2U));
    const unsigned before = writes;
    nx_sdio_io_service(&function_write);
    EXPECT_EQ(before, writes);
    EXPECT_NE(0U, SDIO->DCTRL & SDIO_DCTRL_DTEN);
    EXPECT_NE(NX_REQUEST_SETTLED, nx_request_state(&request.base));

    SDIO->STA = SDIO_STA_DBCKEND;
    nx_sdio_io_service(&function_write);
    EXPECT_EQ(before, writes);
    EXPECT_NE(NX_REQUEST_SETTLED, nx_request_state(&request.base));

    SDIO->DCOUNT = 0U;
    SDIO->STA = SDIO_STA_DATAEND | SDIO_STA_DBCKEND;
    GPIOC->IDR &= ~data_pin;
    nx_sdio_io_service(&function_write);
    EXPECT_EQ(before, writes);
    EXPECT_NE(NX_REQUEST_SETTLED, nx_request_state(&request.base));

    GPIOC->IDR |= data_pin;
    nx_sdio_io_service(&function_write);
    expect_function_result(request, NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(0U, SDIO->DCTRL);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SwitchesCardBeforeHostAndWithdrawsBothBeforeDeselect) {
    init_wide();
    EXPECT_EQ(GPIOC->CRH & 0xFFFFU, 0xAAAAU);
    width_command(true);
    ready_command(transfer_ready);
    ASSERT_EQ(nx_block_port_activate(&port, 5000U), NX_SUCCESS);
    ASSERT_NE(nx_block_port_geometry(&port), nullptr);
    EXPECT_FALSE(nx_block_port_geometry(&port)->writable);
    EXPECT_EQ(SDIO->CLKCR, ready_clock | SDIO_CLKCR_WIDBUS_0);
    read_commands(17U);
    EXPECT_EQ(nx_block_port_read(&port, 17U, output, sizeof(output), 1U, 6000U)
                  .completed_blocks,
              1U);
    ready_command(transfer_ready);
    width_command(false);
    program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
    ready_command((3U << 9U) | (1U << 8U));
    EXPECT_EQ(nx_block_port_stop(&port, 7000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->CLKCR, 0U);
    EXPECT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(GPIOC->CRH, 0x44444444U);
}

TEST_F(F1SdBlock, LostWidthResponseKeepsCardReceiptThroughStopRetry) {
    init_wide();
    width_command(true, SDIO_STA_CCRCFAIL);
    EXPECT_EQ(nx_block_port_activate(&port, 5000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(SDIO->CLKCR, ready_clock);

    ready_command(transfer_ready);
    width_command(false, SDIO_STA_CTIMEOUT);
    EXPECT_EQ(nx_block_port_stop(&port, 6000U), NX_ERROR_TIMEOUT);
    EXPECT_NE(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
    EXPECT_EQ(command_cursor, program.size());

    ready_command(transfer_ready);
    width_command(false);
    program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
    ready_command((3U << 9U) | (1U << 8U));
    EXPECT_EQ(nx_block_port_stop(&port, 7000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_STOPPED);
}

TEST_F(F1SdBlock, FailedHostWidthRestoreRetriesBeforeReleasingOwnership) {
    init_wide();
    width_command(true);
    ready_command(transfer_ready);
    ASSERT_EQ(nx_block_port_activate(&port, 5000U), NX_SUCCESS);

    ready_command(transfer_ready);
    width_command(false);
    blocked_width = true;
    EXPECT_EQ(nx_block_port_stop(&port, 6000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(SDIO->CLKCR, ready_clock | SDIO_CLKCR_WIDBUS_0);
    EXPECT_EQ(command_cursor, program.size());

    blocked_width = false;
    ready_command(transfer_ready);
    width_command(false);
    program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
    ready_command((3U << 9U) | (1U << 8U));
    EXPECT_EQ(nx_block_port_stop(&port, 7000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->CLKCR, 0U);
}

TEST_F(F1SdBlock, FailedHostWidthReadbackAndConfirmedRemovalCloseOnlyHost) {
    init_wide();
    width_command(true);
    blocked_width = true;
    EXPECT_EQ(nx_block_port_activate(&port, 5000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(SDIO->CLKCR, ready_clock);

    EXPECT_EQ(nx_block_port_media_removed(&port), NX_ERROR_STATE);
    GPIOC->IDR = detect_pin;
    EXPECT_EQ(nx_block_port_media_removed(&port), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_stop(&port, 6000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->CLKCR, 0U);
    EXPECT_EQ(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
}

TEST_F(F1SdBlock, RejectsUnacknowledgedCmd55BeforeChangingWidth) {
    init_wide();
    program.push_back({55U, rca_address, SDIO_STA_CMDREND, 0U, 0U, 0U});
    EXPECT_EQ(nx_block_port_activate(&port, 5000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(SDIO->CLKCR, ready_clock);
    stop_commands();
    EXPECT_EQ(nx_block_port_stop(&port, 6000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, FourLineProfileRejectsSdxcBeforeSelectingIt) {
    init_wide();
    program[8].response3 = 0xffff0000U;
    program.resize(9U);
    EXPECT_EQ(nx_block_port_activate(&port, 5000U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->CLKCR, ready_clock);
}

TEST_F(F1SdBlock, Cmd24ConfirmsOnlyAfterAcceptedBlockAndProgrammingReady) {
    ASSERT_NO_FATAL_FAILURE(init_write());
    ASSERT_NE(nx_block_port_geometry(&writable), nullptr);
    ASSERT_TRUE(nx_block_port_geometry(&writable)->writable);
    write_command(42U);
    ready_command(7U << 9U);
    ready_command(transfer_ready);
    output[0] = 0x11U;
    output[1] = 0x22U;
    output[2] = 0x33U;
    output[3] = 0x44U;
    output[508] = 0x5aU;
    const auto done =
        nx_block_port_write(&writable, 42U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(done.result, NX_SUCCESS);
    EXPECT_EQ(done.completed_blocks, 1U);
    EXPECT_EQ(command_cursor, program.size());
    ASSERT_EQ(output_words.size(), words_per_sector);
    EXPECT_EQ(output_words.front(), 0x44332211U);
    EXPECT_EQ(output_words.back(), 0x5aU);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_EQ(SDIO->MASK, 0U);
}

TEST_F(F1SdBlock, SdioFunctionPioSetsCardDetectDisableInOneBitMode) {
    ASSERT_NO_FATAL_FAILURE(prepare_function(false, 1U));
    ASSERT_EQ(nx_sdio_io_activate(&function_read, 6000U), NX_SUCCESS);
    EXPECT_EQ(bus_interface_writes, 1U);
    EXPECT_EQ(SDIO->CLKCR, ready_clock);
    EXPECT_EQ(SDIO->DCTRL | DMA2_Channel4->CCR, 0U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionDmaRejectsUnverifiedCardBusControl) {
    ASSERT_NO_FATAL_FAILURE(prepare_function(false, 1U));
    ASSERT_EQ(
        nx_stm32f1_sdio_dma_prepare(&block.host, NX_STM32F1_SDIO_DMA_READ),
        NX_SUCCESS);
    bus_interface_readback = 0x40U;
    EXPECT_EQ(nx_sdio_io_activate(&function_read, 6000U), NX_ERROR_IO);
    EXPECT_EQ(bus_interface_writes, 1U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    expect_function_dma_withdrawn();
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionDmaRejectsOtherShapesBeforeCommandOrBorrow) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request));

    nx_sdio_io_limits_t limits{};
    ASSERT_EQ(nx_sdio_io_limits(&function_read, &limits), NX_SUCCESS);
    EXPECT_EQ(limits.max_blocks, 1U);
    EXPECT_EQ(limits.max_block_bytes, sizeof(output));
    EXPECT_EQ(limits.buffer_alignment, 4U);
    EXPECT_EQ(limits.unit_bytes_multiple, sizeof(output));

    program.push_back({53U, 0x14000000U | (request.address << 9U),
                       SDIO_STA_CMDREND, 0U, 0U, 0U});
    const unsigned before = writes;
    const size_t first_command = command_cursor;
    request.block_mode = false;
    ASSERT_NE(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    request.block_mode = true;
    request.blocks = 2U;
    EXPECT_NE(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    request.blocks = 1U;
    request.unit_bytes = 256U;
    EXPECT_NE(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    request.unit_bytes = sizeof(output);
    request.address = 0x1fe01U;
    EXPECT_NE(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);
    request.address = 0x1fe00U;
    request.data_bytes = sizeof(output) - 1U;
    EXPECT_NE(nx_sdio_io_submit(&function_read, &request), NX_SUCCESS);

    request.data_bytes = sizeof(output);
    DMA2->ISR = DMA_ISR_TCIF4;
    EXPECT_EQ(nx_sdio_io_submit(&function_read, &request), NX_ERROR_BUSY);
    EXPECT_EQ(DMA2->ISR, DMA_ISR_TCIF4);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(writes, before);
    EXPECT_EQ(command_cursor, first_command);
    expect_function_dma_withdrawn();
}

TEST_F(F1SdBlock, SdioFunctionDmaDataEndWaitsForChannel4AndKeepsChannel5) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request));
    constexpr uint32_t channel5_events = DMA_ISR_TCIF5 | DMA_ISR_TEIF5;
    DMA2->ISR = channel5_events;
    ASSERT_NO_FATAL_FAILURE(submit_function_dma_read(request));
    const size_t issued = command_cursor;
    abort_function_read();

    function_data_end(true);
    nx_sdio_io_service(&function_read);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(words_read, 0U);
    EXPECT_EQ(DMA2->ISR, channel5_events);

    function_dma_tc();
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_SUCCESS, sizeof(output));
    expect_function_dma_data();
    expect_function_dma_withdrawn();
    EXPECT_EQ(DMA2->ISR, channel5_events);
    EXPECT_EQ(words_read, 0U);
    ASSERT_EQ(command_cursor, issued);

    program.resize(issued);
    stop_function();
    ASSERT_EQ(nx_stm32f1_sdio_function_close(&block), NX_SUCCESS);
    EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN);
    EXPECT_EQ(DMA2->ISR, channel5_events);
}

TEST_F(F1SdBlock, SdioFunctionDmaTcWaitsForDataEndAndFinalBlockCrc) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request));
    ASSERT_NO_FATAL_FAILURE(submit_function_dma_read(request));
    const size_t issued = command_cursor;
    abort_function_read();

    function_dma_tc();
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(output[0], 0xa5U);

    function_data_end(false);
    nx_sdio_io_service(&function_read);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(output[0], 0xa5U);

    SDIO->STA |= SDIO_STA_DBCKEND;
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_SUCCESS, sizeof(output));
    expect_function_dma_data();
    expect_function_dma_withdrawn();
    EXPECT_EQ(command_cursor, issued);
}

TEST_F(F1SdBlock, SdioFunctionDmaIrqRequiresCrcInterruptBeforePublishing) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request, true));
    EXPECT_EQ(sdio_irq_priority, data_irq_priority);
    ASSERT_NO_FATAL_FAILURE(submit_function_dma_read(request));
    ASSERT_TRUE(sdio_irq_enabled);
    EXPECT_NE(SDIO->MASK & SDIO_MASK_DBCKENDIE, 0U);
    EXPECT_EQ(DMA2_Channel4->CCR & (DMA_CCR_TCIE | DMA_CCR_TEIE), 0U);

    function_dma_tc();
    function_data_end(false);
    EXPECT_FALSE(deliver_data_irq());
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);

    SDIO->STA |= SDIO_STA_DBCKEND;
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    ASSERT_TRUE(deliver_data_irq());
    EXPECT_EQ(SDIO->MASK, 0U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(output[0], 0xa5U);

    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_SUCCESS, sizeof(output));
    expect_function_dma_data();
    expect_function_dma_withdrawn();
    EXPECT_FALSE(sdio_irq_enabled);
    EXPECT_FALSE(sdio_irq_pending);
    stop_function();
    ASSERT_EQ(nx_stm32f1_sdio_function_close(&block), NX_SUCCESS);
    EXPECT_EQ(sdio_irq_priority, 9U);
}

TEST_F(F1SdBlock, SdioFunctionDmaIrqPendingRetainsBorrowUntilWithdrawal) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request, true));
    ASSERT_NO_FATAL_FAILURE(submit_function_dma_read(request));
    abort_function_read();
    const size_t issued = command_cursor;
    constexpr uint32_t adjacent = DMA_ISR_TCIF5 | DMA_ISR_TEIF5;
    DMA2->ISR = adjacent;
    sdio_irq_pending = block_sdio_irq_ack = true;
    ASSERT_EQ(nx_sdio_io_cancel(&function_read, &request), NX_SUCCESS);

    nx_sdio_io_service(&function_read);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_FALSE(sdio_irq_enabled);
    EXPECT_EQ(SDIO->MASK, 0U);
    EXPECT_EQ(command_cursor, issued);
    EXPECT_EQ(output[0], 0xa5U);

    block_sdio_irq_ack = false;
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_CANCELLED, 0U);
    expect_function_dma_withdrawn();
    EXPECT_FALSE(sdio_irq_pending);
    EXPECT_EQ(DMA2->ISR, adjacent);
    EXPECT_EQ(command_cursor, program.size());

    const uint32_t before = writes;
    nx_stm32f1_sdio_irq(&block);
    EXPECT_EQ(writes, before);
}

TEST_F(F1SdBlock, SdioFunctionDmaIrqReportsLaneErrorWithoutDataInterrupt) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request, true));
    ASSERT_NO_FATAL_FAILURE(submit_function_dma_read(request));
    abort_function_read();
    DMA2->ISR = DMA_ISR_TEIF4 | DMA_ISR_TCIF5;
    ASSERT_FALSE(deliver_data_irq());

    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_IO, 0U);
    expect_function_dma_withdrawn();
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(DMA2->ISR, DMA_ISR_TCIF5);
    EXPECT_FALSE(sdio_irq_enabled);
    EXPECT_FALSE(sdio_irq_pending);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionDmaCancelRetainsBorrowUntilLaneAndCardWithdraw) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request));
    ASSERT_NO_FATAL_FAILURE(submit_function_dma_read(request));
    ASSERT_EQ(nx_sdio_io_cancel(&function_read, &request), NX_SUCCESS);
    const size_t issued = command_cursor;
    program.push_back(direct_command(0U, 6U, 0U, 0x80000001U, 0x800U));
    blocked_dma_disable = true;

    nx_sdio_io_service(&function_read);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_sdio_io_stop(&function_read, 8000U), NX_ERROR_BUSY);
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_NE(DMA2_Channel4->CCR & DMA_CCR_EN, 0U);
    ASSERT_EQ(command_cursor, issued);

    blocked_dma_disable = false;
    nx_sdio_io_service(&function_read);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(command_cursor, issued + 1U);
    expect_function_dma_withdrawn();

    abort_function_read();
    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionDmaTransferErrorWinsOverBothCompletionFlags) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request));
    ASSERT_NO_FATAL_FAILURE(submit_function_dma_read(request));
    abort_function_read();
    function_dma_tc();
    function_data_end(true);
    DMA2->ISR |= DMA_ISR_TEIF4;

    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_IO, 0U);
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(output[sizeof(output) - 1U], 0x5aU);
    expect_function_dma_withdrawn();
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, SdioFunctionDmaRemovalDuringWithdrawalPreventsPublish) {
    nx_sdio_io_request_t request{};
    ASSERT_NO_FATAL_FAILURE(init_function_dma_read(request));
    ASSERT_NO_FATAL_FAILURE(submit_function_dma_read(request));
    const size_t issued = command_cursor;
    abort_function_read();
    function_dma_tc();
    function_data_end(true);
    remove_on_dma_disable = true;

    nx_sdio_io_service(&function_read);
    expect_function_result(request, NX_ERROR_IO, 0U);
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(output[sizeof(output) - 1U], 0x5aU);
    expect_function_dma_withdrawn();
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);

    GPIOC->IDR = data_pin;
    uint8_t value = 0U;
    EXPECT_EQ(nx_sdio_io_read_byte(&function_read, 1U, 0U, &value, 8000U),
              NX_ERROR_STATE);
    ASSERT_EQ(command_cursor, issued);
    EXPECT_EQ(nx_stm32f1_sdio_function_close(&block), NX_SUCCESS);
    EXPECT_EQ(command_cursor, issued);
}

TEST_F(F1SdBlock, FourLineDmaAcquiresOnlyItsFixedLane) {
    DMA2->ISR = DMA_ISR_TCIF5;
    EXPECT_EQ(nx_stm32f1_sdio_block_prepare_four_bit_dma(&block), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_STOPPED);
    EXPECT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN);
    EXPECT_EQ(DMA2->ISR, DMA_ISR_TCIF5);
}

TEST_F(F1SdBlock, FourLineDmaCopiesOnlyAfterWholeBlockAndSafeWithdrawal) {
    ASSERT_NO_FATAL_FAILURE(init_dma());
    DMA2->ISR = DMA_ISR_TCIF5;
    read_commands(17U);
    const auto read =
        nx_block_port_read(&port, 17U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(read.result, NX_SUCCESS);
    EXPECT_EQ(read.completed_blocks, 1U);
    for (unsigned i = 0U; i < words_per_sector; ++i) {
        EXPECT_EQ(output[4U * i], static_cast<uint8_t>(i));
        EXPECT_EQ(output[4U * i + 1U], 0x33U);
    }
    EXPECT_EQ(DMA2_Channel4->CMAR, 0U);
    EXPECT_EQ(DMA2_Channel4->CCR, 0U);
    EXPECT_EQ(DMA2->ISR, DMA_ISR_TCIF5);
    EXPECT_EQ(words_read, 0U);
    EXPECT_EQ(SDIO->MASK | SDIO->DCTRL, 0U);
    stop_dma_commands();
    EXPECT_EQ(nx_block_port_stop(&port, 8000U), NX_SUCCESS);
    EXPECT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(RCC->AHBENR, 0U);
}

TEST_F(F1SdBlock, FourLineDmaIrqCannotPublishACompletedBlockWithoutItsIrq) {
    ASSERT_NO_FATAL_FAILURE(init_dma_irq(false));
    const size_t before = command_cursor;
    read_commands(17U);
    output[0] = 0xa5U;
    output[sizeof(output) - 1U] = 0x5aU;

    const auto read =
        nx_block_port_read(&port, 17U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(read.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(read.completed_blocks, 0U);
    EXPECT_EQ(command_cursor, before + 1U);
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(output[sizeof(output) - 1U], 0x5aU);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
}

TEST_F(F1SdBlock, FourLineDmaIrqRollbackLeavesTheForeignVectorUntouched) {
    RCC->AHBENR = 0U;
    sdio_irq_enabled = sdio_irq_pending = true;
    EXPECT_EQ(nx_stm32f1_sdio_block_prepare_four_bit_dma_irq(&block,
                                                             data_irq_priority),
              NX_ERROR_BUSY);
    ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_TRUE(sdio_irq_enabled);
    EXPECT_TRUE(sdio_irq_pending);
    EXPECT_EQ(sdio_irq_priority, 9U);
    EXPECT_EQ(RCC->AHBENR, 0U);
    EXPECT_TRUE(program.empty());
}

TEST_F(F1SdBlock, FourLineDmaIrqWithdrawsBeforePublishingAndKeepsChannel5) {
    ASSERT_NO_FATAL_FAILURE(init_dma_irq());
    constexpr uint32_t adjacent = DMA_ISR_TCIF5 | DMA_ISR_TEIF5;
    DMA2->ISR = adjacent;
    read_commands(17U);
    const auto read =
        nx_block_port_read(&port, 17U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(read.result, NX_SUCCESS);
    EXPECT_EQ(read.completed_blocks, 1U);
    EXPECT_FALSE(sdio_irq_enabled);
    EXPECT_FALSE(sdio_irq_pending);
    EXPECT_EQ(DMA2->ISR, adjacent);
    EXPECT_EQ(words_read, 0U);
    for (unsigned index = 0U; index < words_per_sector; ++index) {
        EXPECT_EQ(output[4U * index], index);
        EXPECT_EQ(output[4U * index + 1U], 0x33U);
    }
    expect_function_dma_withdrawn();
    EXPECT_EQ(command_cursor, program.size());

    stop_dma_commands();
    ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(sdio_irq_priority, 9U);
    EXPECT_EQ(RCC->AHBENR, 0U);
}

TEST_F(F1SdBlock, FourLineDmaErrorBeforeIrqDoesNotWaitForCompletion) {
    ASSERT_NO_FATAL_FAILURE(init_dma_irq());
    dma_transfer_error = true;
    program.push_back({17U, 18U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
    output[0] = 0xa5U;
    const auto read =
        nx_block_port_read(&port, 18U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(read.result, NX_ERROR_IO);
    EXPECT_EQ(read.completed_blocks, 0U);
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(command_cursor, program.size());

    stop_dma_commands();
    ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(sdio_irq_priority, 9U);
    expect_function_dma_withdrawn();
}

TEST_F(F1SdBlock, FourLineDmaIrqRetainsScratchWhenLatePendingCannotDrain) {
    ASSERT_NO_FATAL_FAILURE(init_dma_irq());
    late_storage_irq = block_sdio_irq_ack = true;
    program.push_back({17U, 19U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
    output[0] = 0xa5U;
    const auto read =
        nx_block_port_read(&port, 19U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(read.result, NX_ERROR_IO);
    EXPECT_EQ(read.completed_blocks, 0U);
    EXPECT_EQ(output[0], 0xa5U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_FALSE(sdio_irq_enabled);
    EXPECT_TRUE(sdio_irq_pending);
    EXPECT_EQ(SDIO->MASK, 0U);
    EXPECT_EQ(nx_block_port_stop(&port, 8000U), NX_ERROR_IO);
    EXPECT_EQ(DMA2_Channel4->CMAR,
              static_cast<uint32_t>(reinterpret_cast<uintptr_t>(dma_target)));
    EXPECT_EQ(command_cursor, program.size());

    block_sdio_irq_ack = false;
    stop_dma_commands();
    ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_FALSE(sdio_irq_pending);
    EXPECT_EQ(sdio_irq_priority, 9U);
    expect_function_dma_withdrawn();
    EXPECT_EQ(output[0], 0xa5U);
}

TEST_F(F1SdBlock, DmaErrorAndStuckDisableNeverRetainThePublicBuffer) {
    ASSERT_NO_FATAL_FAILURE(init_dma());
    program.push_back({17U, 18U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
    dma_transfer_error = true;
    blocked_dma_disable = true;
    output[0] = 0x5aU;
    const auto read =
        nx_block_port_read(&port, 18U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(read.result, NX_ERROR_IO);
    EXPECT_EQ(read.completed_blocks, 0U);
    EXPECT_EQ(output[0], 0x5aU);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_block_port_stop(&port, 8000U), NX_ERROR_IO);
    constexpr uint32_t gates = RCC_AHBENR_DMA2EN | RCC_AHBENR_SDIOEN;
    EXPECT_EQ(RCC->AHBENR & gates, gates);
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_NE(DMA2_Channel4->CCR & DMA_CCR_EN, 0U);
    EXPECT_EQ(DMA2_Channel4->CMAR,
              static_cast<uint32_t>(reinterpret_cast<uintptr_t>(dma_target)));
    EXPECT_EQ(command_cursor, program.size());
    blocked_dma_disable = false;
    stop_dma_commands();
    EXPECT_EQ(nx_block_port_stop(&port, 9000U), NX_SUCCESS);
    EXPECT_EQ(output[0], 0x5aU);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(RCC->AHBENR, 0U);
}

TEST_F(F1SdBlock, DmaCounterAndTcAloneCannotPublishTheBlock) {
    ASSERT_NO_FATAL_FAILURE(init_dma());
    program.push_back({17U, 7U, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
    dma_card_crc = false;
    output[0] = 0x5aU;
    const auto read =
        nx_block_port_read(&port, 7U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(read.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(read.completed_blocks, 0U);
    EXPECT_EQ(output[0], 0x5aU);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    stop_dma_commands();
    EXPECT_EQ(nx_block_port_stop(&port, 8000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, FourLineCmd24ConfirmsWholeBlockThenReturnsToSingleLine) {
    ASSERT_NO_FATAL_FAILURE(init_write(0U, true));
    ASSERT_TRUE(nx_block_port_geometry(&writable)->writable);
    EXPECT_EQ(SDIO->CLKCR, ready_clock | SDIO_CLKCR_WIDBUS_0);
    write_command(42U);
    ready_command(7U << 9U);
    ready_command(transfer_ready);
    output[0] = 0x11U;
    output[508] = 0x5aU;
    const auto done =
        nx_block_port_write(&writable, 42U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(done.result, NX_SUCCESS);
    EXPECT_EQ(done.completed_blocks, 1U);
    ASSERT_EQ(output_words.size(), words_per_sector);
    EXPECT_EQ(output_words.front(), 0x11U);
    EXPECT_EQ(output_words.back(), 0x5aU);

    ready_command(transfer_ready);
    width_command(false);
    program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
    ready_command((3U << 9U) | (1U << 8U));
    EXPECT_EQ(nx_block_port_stop(&writable, 8000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->CLKCR, 0U);
}

TEST_F(F1SdBlock, FourLineTxDmaRequiresCardReadyAndUsesPrivateWords) {
    ASSERT_NO_FATAL_FAILURE(init_dma_write());
    EXPECT_EQ(SDIO->CLKCR, ready_clock | SDIO_CLKCR_WIDBUS_0);
    DMA2->ISR = DMA_ISR_TCIF5;
    write_command(42U);
    ready_command(7U << 9U);
    ready_command(transfer_ready);
    output[0] = 0x11U;
    output[508] = 0x5aU;
    const auto done =
        nx_block_port_write(&writable, 42U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(done.result, NX_SUCCESS);
    EXPECT_EQ(done.completed_blocks, 1U);
    ASSERT_EQ(output_words.size(), words_per_sector);
    EXPECT_EQ(output_words.front(), 0x11U);
    EXPECT_EQ(output_words.back(), 0x5aU);
    EXPECT_EQ(DMA2_Channel4->CCR | DMA2_Channel4->CMAR | SDIO->DCTRL, 0U);
    EXPECT_EQ(DMA2->ISR, DMA_ISR_TCIF5);

    read_commands(43U);
    EXPECT_EQ(
        nx_block_port_read(&writable, 43U, output, sizeof(output), 1U, 8000U)
            .completed_blocks,
        1U);
    EXPECT_EQ(words_read, words_per_sector);
    EXPECT_EQ(DMA2_Channel4->CCR, 0U);
    stop_dma_commands();
    EXPECT_EQ(nx_block_port_stop(&writable, 9000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(RCC->AHBENR, 0U);
}

TEST_F(F1SdBlock, FourLineTxDmaIrqWaitsForCrcAndCardReadiness) {
    ASSERT_NO_FATAL_FAILURE(init_dma_write(true));
    storage_irq_context = &block;
    constexpr uint32_t adjacent = DMA_ISR_TCIF5 | DMA_ISR_TEIF5;
    DMA2->ISR = adjacent;
    write_command(42U);
    ready_command(7U << 9U);
    ready_command(transfer_ready);
    output[0] = 0x5aU;
    output[508] = 0xa5U;

    const auto done =
        nx_block_port_write(&writable, 42U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(done.result, NX_SUCCESS);
    EXPECT_EQ(done.completed_blocks, 1U);
    ASSERT_EQ(output_words.size(), words_per_sector);
    EXPECT_EQ(output_words.front(), 0x5aU);
    EXPECT_EQ(output_words.back(), 0xa5U);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_FALSE(sdio_irq_enabled);
    EXPECT_FALSE(sdio_irq_pending);
    EXPECT_EQ(DMA2->ISR, adjacent);
    expect_function_dma_withdrawn();

    stop_dma_commands();
    ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(sdio_irq_priority, 9U);
}

TEST_F(F1SdBlock, FourLineTxDmaIrqDoesNotArmOnRejectedCmd24) {
    ASSERT_NO_FATAL_FAILURE(init_dma_write(true));
    write_command(7U, 1U << 26U);
    const auto rejected =
        nx_block_port_write(&writable, 7U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(rejected.result, NX_ERROR_IO);
    EXPECT_EQ(rejected.completed_blocks, 0U);
    EXPECT_FALSE(sdio_irq_enabled);
    EXPECT_FALSE(sdio_irq_pending);
    EXPECT_EQ(SDIO->MASK | SDIO->DCTRL | DMA2_Channel4->CCR, 0U);
    EXPECT_TRUE(output_words.empty());
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, FourLineTxDmaIrqMissingReceiptKeepsOnlyPrivateWords) {
    ASSERT_NO_FATAL_FAILURE(init_dma_write(true));
    write_command(7U);
    output[0] = 0x5aU;
    const auto failed =
        nx_block_port_write(&writable, 7U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(failed.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(failed.completed_blocks, 0U);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(nx_block_port_state(&writable), NX_BLOCK_UNCERTAIN);

    output[0] = 0xffU;
    EXPECT_EQ(dma_source[0], 0x5aU);
    stop_dma_commands();
    ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_FALSE(sdio_irq_enabled);
    EXPECT_FALSE(sdio_irq_pending);
    expect_function_dma_withdrawn();
}

TEST_F(F1SdBlock, FourLineTxDmaCounterAndTcCannotPublishWithoutCardCrc) {
    ASSERT_NO_FATAL_FAILURE(init_dma_write());
    write_command(7U);
    dma_card_crc = false;
    const auto failed =
        nx_block_port_write(&writable, 7U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(failed.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(failed.completed_blocks, 0U);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(DMA2->ISR & DMA_ISR_TCIF4, DMA_ISR_TCIF4);
    EXPECT_EQ(nx_block_port_state(&writable), NX_BLOCK_UNCERTAIN);
    stop_dma_commands();
    EXPECT_EQ(nx_block_port_stop(&writable, 8000U), NX_SUCCESS);
}

TEST_F(F1SdBlock, FourLineTxDmaStopRetainsPrivateWordsUntilChannelWithdrawn) {
    ASSERT_NO_FATAL_FAILURE(init_dma_write());
    write_command(7U);
    output[0] = 0x5aU;
    dma_transfer_error = blocked_dma_disable = true;
    const auto failed =
        nx_block_port_write(&writable, 7U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(failed.result, NX_ERROR_IO);
    EXPECT_EQ(failed.completed_blocks, 0U);
    EXPECT_EQ(nx_block_port_state(&writable), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_block_port_stop(&writable, 8000U), NX_ERROR_IO);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(SDIO->DCTRL, 0U);
    EXPECT_NE(DMA2_Channel4->CCR & DMA_CCR_EN, 0U);
    EXPECT_EQ(DMA2_Channel4->CMAR,
              static_cast<uint32_t>(reinterpret_cast<uintptr_t>(dma_source)));
    output[0] = 0xffU;
    EXPECT_EQ(dma_source[0], 0x5aU);

    blocked_dma_disable = false;
    stop_dma_commands();
    EXPECT_EQ(nx_block_port_stop(&writable, 9000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
}

TEST_F(F1SdBlock, FourLineTxDmaArmsOnlyAfterPositiveCmd24Response) {
    ASSERT_NO_FATAL_FAILURE(init_dma_write());
    write_command(7U, 1U << 26U);
    const auto failed =
        nx_block_port_write(&writable, 7U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(failed.result, NX_ERROR_IO);
    EXPECT_EQ(failed.completed_blocks, 0U);
    EXPECT_EQ(DMA2_Channel4->CMAR | DMA2_Channel4->CCR | SDIO->DCTRL, 0U);
    EXPECT_TRUE(output_words.empty());
    EXPECT_EQ(command_cursor, program.size());
    stop_dma_commands();
    EXPECT_EQ(nx_block_port_stop(&writable, 8000U), NX_SUCCESS);
}

TEST_F(F1SdBlock, FourLineUnderrunRetainsNoProgressThroughStopRetry) {
    ASSERT_NO_FATAL_FAILURE(init_write(0U, true));
    write_command(2U);
    fail_after_words = 12U;
    const auto failed =
        nx_block_port_write(&writable, 2U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(failed.result, NX_ERROR_IO);
    EXPECT_EQ(failed.completed_blocks, 0U);
    EXPECT_EQ(output_words.size(), 12U);
    EXPECT_EQ(nx_block_port_state(&writable), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(
        nx_block_port_write(&writable, 2U, output, sizeof(output), 1U, 7500U)
            .result,
        NX_ERROR_STATE);

    ready_command(7U << 9U);
    ready_command(transfer_ready);
    width_command(false, SDIO_STA_CTIMEOUT);
    EXPECT_EQ(nx_block_port_stop(&writable, 8000U), NX_ERROR_TIMEOUT);
    EXPECT_EQ(SDIO->CLKCR, ready_clock | SDIO_CLKCR_WIDBUS_0);
    EXPECT_NE(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
    EXPECT_EQ(command_cursor, program.size());

    ready_command(transfer_ready);
    width_command(false);
    program.push_back({7U, 0U, SDIO_STA_CMDSENT, 0U, 0U, 0U});
    ready_command((3U << 9U) | (1U << 8U));
    EXPECT_EQ(nx_block_port_stop(&writable, 9000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(output_words.size(), 12U);
    EXPECT_EQ(SDIO->CLKCR, 0U);
}

TEST_F(F1SdBlock, FourLineDataEndWithoutCrcTokenCannotConfirmProgress) {
    ASSERT_NO_FATAL_FAILURE(init_write(0U, true));
    write_command(7U);
    send_result_flags = 0U;
    const auto failed =
        nx_block_port_write(&writable, 7U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(failed.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(failed.completed_blocks, 0U);
    EXPECT_EQ(output_words.size(), words_per_sector);
    EXPECT_EQ(SDIO->DCOUNT, 0U);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(nx_block_port_state(&writable), NX_BLOCK_UNCERTAIN);
}

TEST_F(F1SdBlock, WriteProtectionRefusesBeforeAnyCommand) {
    ASSERT_NO_FATAL_FAILURE(init_write(1U << 12U));
    const auto* geometry = nx_block_port_geometry(&writable);
    ASSERT_NE(geometry, nullptr);
    EXPECT_FALSE(geometry->writable);
    const unsigned before = writes;
    EXPECT_EQ(
        nx_block_port_write(&writable, 0U, output, sizeof(output), 1U, 7000U)
            .result,
        NX_ERROR_PERMISSION);
    EXPECT_EQ(writes, before);
    EXPECT_TRUE(output_words.empty());
    EXPECT_EQ(nx_block_port_state(&writable), NX_BLOCK_READY);
}

TEST_F(F1SdBlock, UnderrunDoesNotReplayOrConfirmTheSector) {
    ASSERT_NO_FATAL_FAILURE(init_write());
    const uint64_t outside = nx_block_port_geometry(&writable)->block_count;
    const unsigned untouched = writes;
    EXPECT_EQ(nx_block_port_write(&writable, outside, output, sizeof(output),
                                  1U, 7000U)
                  .result,
              NX_ERROR_INVALID);
    EXPECT_EQ(writes, untouched);
    write_command(2U);
    fail_after_words = 12U;
    const auto failed =
        nx_block_port_write(&writable, 2U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(failed.result, NX_ERROR_IO);
    EXPECT_EQ(failed.completed_blocks, 0U);
    EXPECT_EQ(output_words.size(), 12U);
    EXPECT_EQ(nx_block_port_state(&writable), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(
        nx_block_port_write(&writable, 2U, output, sizeof(output), 1U, 9000U)
            .result,
        NX_ERROR_STATE);
    EXPECT_EQ(command_cursor, program.size());
}

TEST_F(F1SdBlock, DcountAloneCannotConfirmRejectedCardData) {
    ASSERT_NO_FATAL_FAILURE(init_write());
    write_command(7U);
    send_result_flags = SDIO_STA_DCRCFAIL;
    const auto failed =
        nx_block_port_write(&writable, 7U, output, sizeof(output), 1U, 7000U);
    EXPECT_EQ(failed.result, NX_ERROR_IO);
    EXPECT_EQ(failed.completed_blocks, 0U);
    EXPECT_EQ(output_words.size(), words_per_sector);
    EXPECT_EQ(command_cursor, program.size());
    EXPECT_EQ(nx_block_port_state(&writable), NX_BLOCK_UNCERTAIN);
}

TEST_F(F1SdBlock, RejectsLegacyCapacityAndNeverSilentlyReprobes) {
    prepare();
    init(0x1ABU);
    EXPECT_EQ(nx_block_port_activate(&port, 5000U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(command_cursor, 2U);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_block_port_activate(&port, 6000U), NX_ERROR_STATE);
    ASSERT_EQ(nx_block_port_stop(&port, 7000U), NX_SUCCESS);
    command_cursor = 0U;
    init(0x1AAU, ready_flag | voltage);
    EXPECT_EQ(nx_block_port_activate(&port, 12000U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(command_cursor, 6U);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
}

TEST_F(F1SdBlock, KeepsGeometryPrivateUntilReadyAndRetainsStoppedPadFailure) {
    prepare();
    init(0x1AAU, ready_flag | capacity_flag | voltage, 0U);
    EXPECT_EQ(nx_block_port_activate(&port, 5000U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(command_cursor, 9U);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    hold_command = true;
    EXPECT_EQ(nx_block_port_stop(&port, 5500U), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_NE(RCC->AHBENR & RCC_AHBENR_SDIOEN, 0U);
    EXPECT_NE(RCC->APB2ENR & RCC_APB2ENR_IOPCEN, 0U);
    EXPECT_EQ(nx_block_port_media_removed(&port), NX_ERROR_STATE);
    GPIOC->IDR = detect_pin;
    ASSERT_EQ(nx_block_port_media_removed(&port), NX_SUCCESS);
    hold_command = false;
    ASSERT_EQ(nx_block_port_stop(&port, 8000U), NX_SUCCESS);
    ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
    EXPECT_EQ(RCC->AHBENR, RCC_AHBENR_DMA2EN);
}

TEST_F(F1SdBlock, CardDisappearanceBeforeActivationDoesNotPublishGeometry) {
    prepare();
    init();
    lose_detect_after_status = true;
    EXPECT_EQ(nx_block_port_activate(&port, 5000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    ASSERT_EQ(nx_block_port_media_removed(&port), NX_SUCCESS);
    ASSERT_EQ(nx_block_port_stop(&port, 5500U), NX_SUCCESS);
}

TEST_F(F1SdBlock, RejectsInheritedAlternateOutputsOnUnusedDataPins) {
    for (const unsigned shift : {4U, 8U}) {
        GPIOC->CRH = (0x44444444U & ~(0xfU << shift)) | (0xaU << shift);
        const uint32_t original = GPIOC->CRH;
        EXPECT_EQ(nx_stm32f1_sdio_block_prepare(&block), NX_ERROR_BUSY);
        EXPECT_EQ(GPIOC->CRH, original);
        EXPECT_EQ(SDIO->CLKCR, 0U);
        ASSERT_EQ(nx_stm32f1_sdio_block_close(&block), NX_SUCCESS);
        EXPECT_EQ(RCC->APB2ENR, 0U);
    }
}

TEST_F(F1SdBlock, RequiresPhysicalPresenceAndCardReadinessEvidence) {
    prepare();
    GPIOC->IDR = detect_pin;
    const unsigned before = writes;
    EXPECT_EQ(nx_block_port_activate(&port, 1000U), NX_ERROR_STATE);
    EXPECT_EQ(writes, before);
    GPIOC->IDR = 0U;
    init();
    ASSERT_EQ(nx_block_port_activate(&port, 5000U), NX_SUCCESS);
    read_commands(2U, transfer_ready | (1U << 19U));
    EXPECT_EQ(nx_block_port_read(&port, 2U, output, sizeof(output), 1U, 6000U)
                  .completed_blocks,
              0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(
        nx_block_port_read(&port, 2U, output, sizeof(output), 1U, 7000U).result,
        NX_ERROR_STATE);
    program.push_back(
        {13U, rca_address, SDIO_STA_CMDREND, transfer_ready, 0U, 0U});
    ASSERT_EQ(nx_block_port_sync(&port, 7000U), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_READY);
    GPIOC->IDR = detect_pin;
    ASSERT_EQ(nx_block_port_media_removed(&port), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_activate(&port, 7000U), NX_ERROR_STATE);
    ASSERT_EQ(nx_block_port_stop(&port, 7000U), NX_SUCCESS);
    EXPECT_EQ(command_cursor, program.size());
}
} /* namespace */

extern "C" bool nx_stm32f1_system_live(void) {
    return system_live;
}

extern "C" nx_time_us_t nx_time_now_us(void) {
    return freeze_time ? now : now++;
}

extern "C" uint32_t nx_sdio_model_irq_enabled(IRQn_Type irq) {
    EXPECT_EQ(irq, SDIO_IRQn);
    return sdio_irq_enabled;
}

extern "C" uint32_t nx_sdio_model_irq_pending(IRQn_Type irq) {
    EXPECT_EQ(irq, SDIO_IRQn);
    return sdio_irq_pending;
}

extern "C" uint32_t nx_sdio_model_irq_active(IRQn_Type irq) {
    EXPECT_EQ(irq, SDIO_IRQn);
    return sdio_irq_active;
}

extern "C" uint32_t nx_sdio_model_irq_priority(IRQn_Type irq) {
    EXPECT_EQ(irq, SDIO_IRQn);
    return sdio_irq_priority;
}

extern "C" void nx_sdio_model_irq_enable(IRQn_Type irq) {
    EXPECT_EQ(irq, SDIO_IRQn);
    sdio_irq_enabled = true;
}

extern "C" void nx_sdio_model_irq_disable(IRQn_Type irq) {
    EXPECT_EQ(irq, SDIO_IRQn);
    sdio_irq_enabled = false;
}

extern "C" void nx_sdio_model_irq_ack(IRQn_Type irq) {
    EXPECT_EQ(irq, SDIO_IRQn);
    if (!block_sdio_irq_ack)
        sdio_irq_pending = false;
}

extern "C" void nx_sdio_model_irq_set_priority(IRQn_Type irq,
                                               uint32_t priority) {
    EXPECT_EQ(irq, SDIO_IRQn);
    sdio_irq_priority = priority;
}

extern "C" void nx_sdio_model_write(volatile uint32_t* reg, uint32_t value) {
    ++writes;
    if (reg == &DMA2_Channel4->CCR && (value & DMA_CCR_EN) == 0U &&
        (DMA2_Channel4->CCR & DMA_CCR_EN) != 0U) {
        EXPECT_EQ(SDIO->DCTRL, 0U);
        if (blocked_dma_disable)
            return;
        if (remove_on_dma_disable)
            GPIOC->IDR = detect_pin;
    }
    if (reg == &DMA2->IFCR) {
        constexpr uint32_t channel4_events =
            DMA_IFCR_CTCIF4 | DMA_IFCR_CHTIF4 | DMA_IFCR_CTEIF4;
        EXPECT_NE(value, 0U);
        EXPECT_EQ(value & ~channel4_events, 0U);
        DMA2->ISR &= ~value;
    }
    if (reg == &SDIO->CLKCR && (value & SDIO_CLKCR_CLKEN) != 0U) {
        if (((value ^ SDIO->CLKCR) & SDIO_CLKCR_WIDBUS_0) != 0U) {
            EXPECT_EQ(writer_last_command, 6U);
            EXPECT_EQ(SDIO->ARG, (value & SDIO_CLKCR_WIDBUS_0) != 0U ? 2U : 0U);
            if (blocked_width)
                return;
        }
        if (SDIO->CLKCR == 0U)
            detect_clock_start = now;
    }
    if (reg == &SDIO->ICR && !blocked_icr)
        SDIO->STA &= ~value;
    if (reg == &SDIO->CMD && (value & SDIO_CMD_CPSMEN) != 0U) {
        if (hold_command)
            SDIO->STA |= SDIO_STA_CMDACT;
        else {
            const uint32_t command = value & SDIO_CMD_CMDINDEX;
            if (command == 52U && SDIO->ARG == 0x88000e80U) {
                /* The read-only SCSI bit can coexist with CD Disable. */
                EXPECT_EQ(SDIO->DCTRL, 0U);
                ++bus_interface_writes;
                pending_flags = SDIO_STA_CMDREND;
                pending_response = bus_interface_readback;
            } else if (scripted) {
                ASSERT_LT(command_cursor, program.size());
                const auto& next = program[command_cursor++];
                EXPECT_EQ(command, next.index);
                EXPECT_EQ(SDIO->ARG, next.arg);
                if (mmc_script) {
                    const bool od = command == 0U || command == 1U ||
                                    command == 2U || command == 3U;
                    EXPECT_EQ((GPIOD->CRL >> 8U) & 0xfU, od ? 0xeU : 0xaU);
                }
                if (command == 0U)
                    reset_command_at = now;
                if (command == 7U && next.arg == 0U) {
                    EXPECT_EQ(SDIO->CLKCR, ready_clock);
                }
                if (command == 13U && lose_detect_after_status)
                    GPIOC->IDR = detect_pin;
                pending_flags = next.flags;
                pending_response = next.response;
                SDIO->RESP2 = next.response2;
                SDIO->RESP3 = next.response3;
                SDIO->RESP4 = next.response4;
            }
            if (command == 13U && dma_source != nullptr &&
                writer_last_command == 24U) {
                EXPECT_EQ(
                    DMA2_Channel4->CCR | DMA2_Channel4->CMAR | SDIO->DCTRL, 0U);
            }
            if (deferred_function_dma && command == 52U &&
                SDIO->ARG == 0x80000c01U) {
                EXPECT_EQ(DMA2_Channel4->CCR | DMA2_Channel4->CPAR |
                              DMA2_Channel4->CMAR | DMA2_Channel4->CNDTR |
                              SDIO->DCTRL,
                          0U);
            }
            writer_last_command = command;
            if (command == 24U) {
                EXPECT_EQ(SDIO->DCTRL, 0U);
                EXPECT_EQ(SDIO->DLEN, 512U);
                EXPECT_EQ(DMA2_Channel4->CCR, 0U);
                EXPECT_FALSE(sdio_irq_enabled);
            }
            SDIO->STA |= pending_flags;
            SDIO->RESPCMD = command + (wrong_index ? 1U : 0U);
            SDIO->RESP1 = pending_response;
            const bool function_tx =
                command == 53U && (SDIO->ARG & (1U << 31U)) != 0U;
            if (function_tx) {
                EXPECT_EQ(SDIO->DCTRL, 0U);
                EXPECT_TRUE(output_words.empty());
            }
            if (command == 17U || (command == 53U && !function_tx) ||
                (mmc_script && command == 8U)) {
                words_read = 0U;
                SDIO->DCOUNT = command == 53U ? SDIO->DLEN : 512U;
                const uint32_t dma_enable = SDIO->DCTRL & SDIO_DCTRL_DMAEN;
                const bool deferred = command == 53U && deferred_function_dma;
                if (command == 53U)
                    expect_function_data(SDIO->DCTRL,
                                         SDIO_DCTRL_DTDIR | dma_enable);
                if (dma_enable != 0U) {
                    ASSERT_NE(dma_target, nullptr);
                    EXPECT_EQ(SDIO->CLKCR,
                              command == 53U
                                  ? ready_clock
                                  : ready_clock | SDIO_CLKCR_WIDBUS_0);
                    EXPECT_EQ(DMA2_Channel4->CCR, DMA_CCR_EN | DMA_CCR_MINC |
                                                      DMA_CCR_PSIZE_1 |
                                                      DMA_CCR_MSIZE_1);
                    EXPECT_EQ(DMA2_Channel4->CNDTR, words_per_sector);
                    EXPECT_EQ(DMA2_Channel4->CMAR,
                              static_cast<uint32_t>(
                                  reinterpret_cast<uintptr_t>(dma_target)));
                    EXPECT_EQ(DMA2_Channel4->CPAR,
                              static_cast<uint32_t>(
                                  reinterpret_cast<uintptr_t>(&SDIO->FIFO)));
                    if (deferred) {
                        SDIO->STA |= SDIO_STA_RXACT;
                    } else if (dma_transfer_error) {
                        dma_target[0] = 0x3300U;
                        DMA2->ISR |= DMA_ISR_TEIF4;
                        SDIO->STA |= SDIO_STA_RXACT;
                    } else {
                        for (unsigned i = 0U; i < words_per_sector; ++i)
                            dma_target[i] = 0x3300U | i;
                        DMA2_Channel4->CNDTR = 0U;
                        DMA2->ISR |= DMA_ISR_TCIF4;
                        SDIO->DCOUNT = 0U;
                        SDIO->STA |= SDIO_STA_DATAEND;
                        if (dma_card_crc)
                            SDIO->STA |= SDIO_STA_DBCKEND;
                        if (command == 17U)
                            dispatch_storage_data_irq();
                    }
                } else {
                    SDIO->STA |= SDIO_STA_RXACT;
                    if (!deferred && generated_words != 0U)
                        SDIO->STA |= SDIO_STA_RXDAVL;
                }
            }
        }
    } else if (reg == &SDIO->CMD && !hold_command) {
        SDIO->STA &= ~static_cast<uint32_t>(SDIO_STA_CMDACT);
    }
    if (reg == &SDIO->DCTRL && (value & SDIO_DCTRL_DTEN) != 0U &&
        (value & SDIO_DCTRL_DTDIR) == 0U) {
        const bool function_tx = writer_last_command == 53U;
        if (function_tx) {
            expect_function_data(value, 0U);
            EXPECT_EQ(pending_response & NX_STM32F1_SDIO_R5_ERRORS, 0U);
        } else {
            EXPECT_EQ(writer_last_command, 24U);
        }
        SDIO->DCOUNT = SDIO->DLEN;
        SDIO->STA |= SDIO_STA_TXFIFOHE | SDIO_STA_TXACT;
        if (dma_source != nullptr) {
            EXPECT_NE(value & SDIO_DCTRL_DMAEN, 0U);
            EXPECT_EQ(DMA2_Channel4->CCR, DMA_CCR_EN | DMA_CCR_MINC |
                                              DMA_CCR_PSIZE_1 |
                                              DMA_CCR_MSIZE_1 | DMA_CCR_DIR);
            EXPECT_EQ(DMA2_Channel4->CNDTR, words_per_sector);
            EXPECT_EQ(
                DMA2_Channel4->CMAR,
                static_cast<uint32_t>(reinterpret_cast<uintptr_t>(dma_source)));
            EXPECT_EQ(DMA2_Channel4->CPAR,
                      static_cast<uint32_t>(
                          reinterpret_cast<uintptr_t>(&SDIO->FIFO)));
            if (dma_transfer_error) {
                DMA2->ISR |= DMA_ISR_TEIF4;
            } else {
                output_words.assign(dma_source, dma_source + words_per_sector);
                DMA2_Channel4->CNDTR = 0U;
                DMA2->ISR |= DMA_ISR_TCIF4;
                SDIO->DCOUNT = 0U;
                SDIO->STA &=
                    ~static_cast<uint32_t>(SDIO_STA_TXACT | SDIO_STA_TXFIFOHE);
                SDIO->STA |= SDIO_STA_DATAEND;
                if (dma_card_crc)
                    SDIO->STA |= SDIO_STA_DBCKEND;
                if (!function_tx)
                    dispatch_storage_data_irq();
            }
        } else {
            EXPECT_EQ(value & SDIO_DCTRL_DMAEN, 0U);
        }
    }
    if (reg == &SDIO->FIFO) {
        if (writer_last_command == 53U)
            EXPECT_TRUE(nx_arch_irq_is_masked());
        else
            EXPECT_EQ(writer_last_command, 24U);
        EXPECT_EQ(SDIO->DCTRL & (SDIO_DCTRL_DTEN | SDIO_DCTRL_DTDIR),
                  SDIO_DCTRL_DTEN);
        output_words.push_back(value);
        ASSERT_GE(SDIO->DCOUNT, 4U);
        SDIO->DCOUNT -= 4U;
        if ((fail_after_words != 0U &&
             output_words.size() == fail_after_words) ||
            SDIO->DCOUNT == 0U) {
            SDIO->STA &= ~static_cast<uint32_t>(
                SDIO_STA_TXACT | SDIO_STA_TXDAVL | SDIO_STA_TXFIFOHE);
            SDIO->STA |= SDIO->DCOUNT == 0U
                             ? static_cast<uint32_t>(SDIO_STA_DATAEND) |
                                   send_result_flags
                             : static_cast<uint32_t>(SDIO_STA_TXUNDERR);
        }
    }
    if (reg == &SDIO->DCTRL && value == 0U && !hold_data)
        SDIO->STA &=
            ~static_cast<uint32_t>(SDIO_STA_RXACT | SDIO_STA_TXACT |
                                   SDIO_STA_TXDAVL | SDIO_STA_TXFIFOHE);
    *reg = value;
}

extern "C" uint32_t nx_sdio_model_fifo(void) {
    ++words_read;
    if (SDIO->DCOUNT >= 4U)
        SDIO->DCOUNT -= 4U;
    if (words_read >= generated_words) {
        SDIO->STA &= ~static_cast<uint32_t>(SDIO_STA_RXDAVL);
        if (!hold_data)
            SDIO->STA &= ~static_cast<uint32_t>(SDIO_STA_RXACT);
        SDIO->STA |= SDIO_STA_DATAEND | final_data_flags;
    }
    return mmc_script && writer_last_command == 8U ? extended[words_read - 1U]
                                                   : words_read;
}

extern "C" void nx_sdio_model_bsrr(GPIO_TypeDef* gpio, uint32_t value) {
    gpio->ODR = (gpio->ODR | (value & UINT16_MAX)) & ~(value >> 16U);
}
