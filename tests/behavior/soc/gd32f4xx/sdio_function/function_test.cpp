/**
 * \file            function_test.cpp
 * \brief           Explicit card-function discovery and bounded control
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_sdio.h"
#include "nexus/arch/arch.h"
#include "sdio_function.h"
#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <vector>
namespace {
std::array<uint32_t, 64> regs, pc, pd;
std::array<uint32_t, 256> rcu;
std::array<std::array<uint8_t, 0x20000>, 8> card;
std::vector<uint32_t> arguments;
std::vector<unsigned> commands;
uint32_t* previous;
uint32_t previous_value, previous_address;
bool ready, privileged, isr, masked, command_crc, r5_error, hold_ready, combo;
unsigned functions;
unsigned fifo_bytes, fifo_copied;
uint32_t transfer_address;
uint8_t transfer_function;
bool transfer_write, transfer_increment, data_crc, hold_completion, hold_drain;
bool command53_seen, write_aborted_early;
bool refuse_clear_once, refuse_command_clear_once, stalled_tx_queue,
    lose_gate_after_fifo;
unsigned inaccessible_sdio_accesses;
bool card_selected;
unsigned fail_command_once, illegal_unselected_commands;
bool lose_gate_on_final_clear, expire_on_final_clear;
void complete_data() {
    regs[0x30U / 4U] = 0U;
    regs[0x34U / 4U] &=
        ~static_cast<uint32_t>(SDIO_STAT_RXRUN | SDIO_STAT_TXRUN |
                               SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL);
    regs[0x34U / 4U] |= SDIO_STAT_DTEND | SDIO_STAT_DTBLKEND;
    if (data_crc)
        regs[0x34U / 4U] |= SDIO_STAT_DTCRCERR;
    if (hold_drain && !transfer_write)
        regs[0x34U / 4U] |= SDIO_STAT_RXRUN;
    regs[0x2cU / 4U] &= ~static_cast<uint32_t>(SDIO_DATACTL_DATAEN);
    pc[0x10U / 4U] |= GPIO_PIN_8;
}
nx_time_us_t ticks;
void hardware() {
    if (previous_address == SDIO + 0x80U && previous && command53_seen) {
        if (transfer_write) {
            for (unsigned i = 0U; i < 4U && fifo_copied < fifo_bytes; ++i) {
                card[transfer_function]
                    [transfer_address +
                     (transfer_increment ? fifo_copied : 0U)] =
                        static_cast<uint8_t>(*previous >> (8U * i));
                ++fifo_copied;
            }
        } else {
            fifo_copied += 4U;
            if (lose_gate_after_fifo) {
                lose_gate_after_fifo = false;
                rcu[0x44U / 4U] &= ~static_cast<uint32_t>(RCU_APB2EN_SDIOEN);
            }
        }
        regs[0x30U / 4U] = fifo_bytes - fifo_copied;
        if (fifo_copied >= fifo_bytes && !hold_completion)
            complete_data();
    }
    if (previous && *previous != previous_value) {
        if (previous_address == SDIO + 0x2cU &&
            !(*previous & SDIO_DATACTL_DATAEN) &&
            (previous_value & SDIO_DATACTL_DATAEN) && transfer_write &&
            (regs[0x34U / 4U] & (SDIO_STAT_TXRUN | SDIO_STAT_TXDTVAL)))
            write_aborted_early = true;
        if (previous_address == SDIO + 0x38U) {
            if (refuse_clear_once && *previous == 0x7ffU)
                refuse_clear_once = false;
            else if (refuse_command_clear_once && *previous == 0xc5U)
                refuse_command_clear_once = false;
            else
                regs[0x34U / 4U] &= ~*previous;
            *previous = 0U;
            if (command53_seen && !commands.empty() && commands.back() == 52U &&
                ((arguments.back() >> 9U) & 0x1ffffU) == 3U) {
                if (lose_gate_on_final_clear) {
                    lose_gate_on_final_clear = false;
                    rcu[0x44U / 4U] &=
                        ~static_cast<uint32_t>(RCU_APB2EN_SDIOEN);
                }
                if (expire_on_final_clear) {
                    expire_on_final_clear = false;
                    ticks += 200000U;
                }
            }
        }
        if (previous_address == RCU_BASE + 0xccU &&
            (*previous & RCU_ADDINT_IRC48MSTBIC))
            *previous &= ~static_cast<uint32_t>(RCU_ADDINT_IRC48MSTBIF |
                                                RCU_ADDINT_IRC48MSTBIC);
        if (previous_address == SDIO + 0xcU &&
            (*previous & SDIO_CMDCTL_CSMEN)) {
            const unsigned cmd = *previous & 63U;
            const uint32_t arg = regs[2];
            commands.push_back(cmd);
            arguments.push_back(arg);
            uint32_t reply = 0U;
            if (cmd == 5U)
                reply =
                    0x80300000U | (functions << 28U) | (combo ? 1U << 27U : 0U);
            if (cmd == 3U)
                reply = 0x12340000U;
            if (cmd == 7U)
                card_selected = arg == 0x12340000U;
            if (cmd == 53U) {
                command53_seen = true;
                transfer_write = (arg & (1U << 31U)) != 0U;
                transfer_increment = (arg & (1U << 26U)) != 0U;
                transfer_function = static_cast<uint8_t>((arg >> 28U) & 7U);
                transfer_address = (arg >> 9U) & 0x1ffffU;
                unsigned count = arg & 511U;
                if (arg & (1U << 27U)) {
                    unsigned base = static_cast<unsigned>(transfer_function)
                                    << 8U;
                    fifo_bytes =
                        count *
                        (card[0][base + 0x10U] |
                         (static_cast<unsigned>(card[0][base + 0x11U]) << 8U));
                } else
                    fifo_bytes = count ? count : 512U;
                fifo_copied = 0U;
                regs[0x30U / 4U] = fifo_bytes;
                if (!transfer_write) {
                    EXPECT_NE(regs[0x2cU / 4U] & SDIO_DATACTL_DATADIR, 0U);
                    EXPECT_NE(regs[0x2cU / 4U] & SDIO_DATACTL_DATAEN, 0U);
                    regs[0x34U / 4U] |= SDIO_STAT_RXRUN | SDIO_STAT_RXDTVAL;
                }
            }
            if (cmd == 52U) {
                const unsigned fn = (arg >> 28U) & 7U;
                const uint32_t addr = (arg >> 9U) & 0x1ffffU;
                const bool reset =
                    fn == 0U && addr == 6U && (arg & (1U << 31U)) && (arg & 8U);
                if (!card_selected && !reset) {
                    ++illegal_unselected_commands;
                    reply |= 1U << 11U;
                }
                if (arg & (1U << 31U)) {
                    card[fn][addr] = static_cast<uint8_t>(arg);
                    if (fn == 0U && addr == 6U && (arg & 8U)) {
                        card[0][2] = card[0][3] = card[0][4] = card[0][5] = 0U;
                        card_selected = false;
                    }
                    if (fn == 0U && addr == 2U && !hold_ready)
                        card[0][3] = card[0][2];
                }
                reply |= card[fn][addr] | (r5_error ? 1U << 8U : 0U);
            }
            regs[0x14U / 4U] = reply;
            regs[0x10U / 4U] = cmd;
            const bool failed =
                fail_command_once != 0U && fail_command_once == cmd;
            if (failed)
                fail_command_once = 0U;
            regs[0x34U / 4U] |= command_crc || failed ? SDIO_STAT_CCRCERR
                                : (*previous & SDIO_CMDCTL_CMDRESP)
                                    ? SDIO_STAT_CMDRECV
                                    : SDIO_STAT_CMDSEND;
            *previous &= ~static_cast<uint32_t>(SDIO_CMDCTL_CSMEN);
        }
    }
    if (command53_seen && transfer_write &&
        (regs[0x2cU / 4U] & SDIO_DATACTL_DATAEN)) {
        EXPECT_EQ(regs[0x2cU / 4U] & SDIO_DATACTL_DATADIR, 0U);
        regs[0x34U / 4U] |= SDIO_STAT_TXRUN | SDIO_STAT_TFH | SDIO_STAT_TXDTVAL;
        if (fifo_copied >= fifo_bytes && !hold_completion)
            complete_data();
        if (stalled_tx_queue) {
            regs[0x34U / 4U] &= ~static_cast<uint32_t>(SDIO_STAT_TXRUN);
            regs[0x34U / 4U] |= SDIO_STAT_TXDTVAL;
            regs[0x30U / 4U] = fifo_bytes;
            pc[0x10U / 4U] |= GPIO_PIN_8;
        }
    }
    if (command53_seen && !transfer_write &&
        !(regs[0x2cU / 4U] & SDIO_DATACTL_DATAEN) && !hold_drain) {
        regs[0x34U / 4U] &= ~static_cast<uint32_t>(SDIO_STAT_RXRUN);
        if (fifo_bytes - fifo_copied > 128U)
            fifo_bytes = fifo_copied + 128U;
    }
    if (rcu[0xc0U / 4U] & RCU_ADDCTL_IRC48MEN) {
        if (!(rcu[0xc0U / 4U] & RCU_ADDCTL_IRC48MSTB))
            rcu[0xccU / 4U] |= RCU_ADDINT_IRC48MSTBIF;
        rcu[0xc0U / 4U] |= RCU_ADDCTL_IRC48MSTB;
    } else
        rcu[0xc0U / 4U] &= ~static_cast<uint32_t>(RCU_ADDCTL_IRC48MSTB);
    previous = nullptr;
}
class SdioFunctions : public testing::Test {
  protected:
    nx_gd32_sdio_function_t owner{};
    nx_gd32_sdio_payload_t payload{};
    nx_sdio_io_request_t request{};
    std::array<uint32_t, 128> data{};
    nx_gd32_sdio_function_config_t config{
        {65535U, 100000U, 1U, 1U, false}, nullptr, 0U, 0U, false};
    nx_sdio_io_port_t port{&nx_gd32_sdio_function_ops, &owner};
    nx_block_port_t block{&nx_gd32_sdio_function_block_ops, &owner};
    void* cortex{MAP_FAILED};
    void SetUp() override {
        regs = {};
        pc = {};
        pd = {};
        rcu = {};
        card = {};
        commands.clear();
        arguments.clear();
        previous = nullptr;
        previous_value = previous_address = 0U;
        ready = privileged = true;
        isr = masked = command_crc = r5_error = hold_ready = combo = false;
        fifo_bytes = fifo_copied = 0U;
        transfer_address = 0U;
        transfer_function = 0U;
        transfer_write = transfer_increment = data_crc = hold_completion =
            hold_drain = false;
        command53_seen = write_aborted_early = false;
        refuse_clear_once = refuse_command_clear_once = stalled_tx_queue =
            lose_gate_after_fifo = false;
        inaccessible_sdio_accesses = 0U;
        card_selected = false;
        lose_gate_on_final_clear = expire_on_final_clear = false;
        fail_command_once = illegal_unselected_commands = 0U;
        for (unsigned i = 0U; i < 512U; ++i)
            card[1][0x1000U + i] = static_cast<uint8_t>(i);
        functions = 2U;
        ticks = 10U;
        rcu[0x30U / 4U] = RCU_AHB1EN_PCEN | RCU_AHB1EN_PDEN;
        pc[0x10U / 4U] = GPIO_PIN_8;
        card[0][0] = 0x32U;
        card[0][8] = 2U;
        card[0][9] = 0U;
        card[0][10] = 0x10U;
        card[0][0x100] = 0x0fU;
        card[0][0x101] = 0x21U;
        card[0][0x109] = 0U;
        card[0][0x10a] = 0x20U;
        card[0][0x200] = 0x02U;
        card[0][0x209] = 0U;
        card[0][0x20a] = 0x30U;
        cortex = mmap(reinterpret_cast<void*>(0xe000e000U), 4096U,
                      PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_NE(cortex, MAP_FAILED);
    }
    void TearDown() override {
        if (cortex != MAP_FAILED) {
            EXPECT_EQ(munmap(cortex, 4096U), 0);
        }
    }
    void Prepare() {
        ASSERT_EQ(nx_gd32_sdio_function_prepare(&owner, &config), NX_SUCCESS);
    }
    void Activate() {
        Prepare();
        ASSERT_EQ(nx_sdio_io_activate(&port, ticks + 100000U), NX_SUCCESS);
    }
    void Payload(bool write = false, uint16_t unit = 16U) {
        port.ops = &nx_gd32_sdio_function_payload_ops;
        block.ops = &nx_gd32_sdio_function_payload_block_ops;
        config.payload = &payload;
        config.max_blocks = 1U;
        config.max_unit_bytes = write ? 32U : 512U;
        config.write = write;
        Activate();
        ASSERT_EQ(nx_sdio_io_enable(&port, 1U, true, ticks + 100000U),
                  NX_SUCCESS);
        nx_request_initialize(&request.base);
        ASSERT_EQ(nx_request_prepare(&request.base, ticks + 100000U),
                  NX_SUCCESS);
        request.data = data.data();
        request.data_bytes = sizeof(data);
        request.blocks = 1U;
        request.address = 0x1000U;
        request.unit_bytes = unit;
        request.function = 1U;
        request.write = write;
        request.increment = true;
        request.block_mode = false;
    }
    void Finish() {
        for (unsigned n = 0U;
             n < 100U && nx_request_state(&request.base) != NX_REQUEST_SETTLED;
             ++n)
            nx_sdio_io_service(&port);
    }
    void Result(nx_result_t expected, size_t bytes) {
        nx_result_t found = NX_ERROR_BUSY;
        size_t count = SIZE_MAX;
        ASSERT_EQ(nx_request_result(&request.base, &found, &count), NX_SUCCESS);
        EXPECT_EQ(found, expected);
        EXPECT_EQ(count, bytes);
    }
};
} /* namespace */
extern "C" volatile uint32_t* nx_gd_sdio_test_register(uint32_t address) {
    hardware();
    previous_address = address;
    if (address >= SDIO && address < SDIO + sizeof(regs)) {
        if (!(rcu[0x44U / 4U] & RCU_APB2EN_SDIOEN) ||
            (rcu[0x24U / 4U] & RCU_APB2RST_SDIORST))
            ++inaccessible_sdio_accesses;
        EXPECT_NE(rcu[0x44U / 4U] & RCU_APB2EN_SDIOEN, 0U);
        previous = &regs[(address - SDIO) / 4U];
        if (address == SDIO + 0x80U && command53_seen && !transfer_write) {
            uint32_t word = 0U;
            for (unsigned i = 0U; i < 4U && fifo_copied + i < fifo_bytes; ++i)
                word |= static_cast<uint32_t>(
                            card[transfer_function]
                                [transfer_address +
                                 (transfer_increment ? fifo_copied + i : 0U)])
                        << (8U * i);
            *previous = word;
        }
    } else if (address >= GPIOC && address < GPIOC + sizeof(pc))
        previous = &pc[(address - GPIOC) / 4U];
    else if (address >= GPIOD && address < GPIOD + sizeof(pd))
        previous = &pd[(address - GPIOD) / 4U];
    else if (address >= RCU_BASE && address < RCU_BASE + sizeof(rcu))
        previous = &rcu[(address - RCU_BASE) / 4U];
    else {
        ADD_FAILURE() << "Unexpected MMIO";
        previous = &regs.back();
    }
    previous_value = *previous;
    return previous;
}
extern "C" bool nx_arch_is_privileged(void) {
    return privileged;
}
extern "C" bool nx_arch_in_isr(void) {
    return isr;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return masked;
}
extern "C" bool nx_gd32_system_ready(void) {
    return ready;
}
extern "C" void nx_arch_dsb(void) {
    hardware();
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    hardware();
    return ++ticks;
}
TEST_F(SdioFunctions,
       PreparationIsEffectfulInfrastructureButNeverDiscoversACard) {
    Prepare();
    EXPECT_TRUE(commands.empty());
    EXPECT_EQ(nx_block_port_geometry(&block), nullptr);
    EXPECT_EQ(nx_gd32_sdio_function_close(&owner), NX_SUCCESS);
}
TEST_F(SdioFunctions,
       ExplicitIoDiscoveryUsesCmd5ResetAndRcaRatherThanMemoryFallback) {
    Activate();
    EXPECT_EQ(owner.functions, 2U);
    EXPECT_EQ(owner.enabled, 0U);
    EXPECT_NE(std::find(commands.begin(), commands.end(), 52U), commands.end());
    EXPECT_EQ(std::find(commands.begin(), commands.end(), 41U), commands.end());
    EXPECT_EQ(std::find(commands.begin(), commands.end(), 9U), commands.end());
}
TEST_F(SdioFunctions,
       CopiesCisAndInterfaceFactsWithoutPretendingBlockGeometry) {
    Activate();
    nx_sdio_io_info_t info{};
    ASSERT_EQ(nx_sdio_io_inspect(&port, &info, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(info.function_count, 2U);
    EXPECT_FALSE(info.memory_present);
    EXPECT_EQ(info.common_cis_address, 0x1000U);
    EXPECT_EQ(info.functions[0].cis_address, 0x2000U);
    EXPECT_EQ(info.functions[0].interface_code, 0x21U);
    EXPECT_EQ(info.functions[1].interface_code, 2U);
    EXPECT_EQ(nx_block_port_geometry(&block), nullptr);
}
TEST_F(SdioFunctions,
       EnableWaitsForExactIorTransitionAndDisableObservesReturn) {
    Activate();
    ASSERT_EQ(nx_sdio_io_enable(&port, 1U, true, ticks + 10000U), NX_SUCCESS);
    EXPECT_EQ(owner.enabled, 2U);
    EXPECT_EQ(card[0][2], 2U);
    EXPECT_EQ(card[0][3], 2U);
    ASSERT_EQ(nx_sdio_io_enable(&port, 1U, false, ticks + 10000U), NX_SUCCESS);
    EXPECT_EQ(owner.enabled, 0U);
}
TEST_F(SdioFunctions, TypedCmd52EncodesSelectedFunctionAddressAndDirection) {
    Activate();
    ASSERT_EQ(nx_sdio_io_enable(&port, 1U, true, ticks + 10000U), NX_SUCCESS);
    ASSERT_EQ(nx_sdio_io_write_byte(&port, 1U, 0x1234U, 0xa5U, ticks + 10000U),
              NX_SUCCESS);
    EXPECT_EQ(arguments.back(), 0x90000000U | (0x1234U << 9U) | 0xa5U);
    uint8_t value = 0U;
    ASSERT_EQ(nx_sdio_io_read_byte(&port, 1U, 0x1234U, &value, ticks + 10000U),
              NX_SUCCESS);
    EXPECT_EQ(value, 0xa5U);
    EXPECT_EQ(arguments.back(), 0x10000000U | (0x1234U << 9U));
}
TEST_F(SdioFunctions,
       UnsupportedFunctionZeroWritesAndUnknownFunctionsHaveNoEffect) {
    Activate();
    auto n = commands.size();
    EXPECT_EQ(nx_sdio_io_write_byte(&port, 0U, 2U, 0xffU, ticks + 10000U),
              NX_ERROR_PERMISSION);
    EXPECT_EQ(nx_sdio_io_enable(&port, 3U, true, ticks + 10000U),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_sdio_io_write_byte(&port, 1U, 0x20000U, 0U, ticks + 10000U),
              NX_ERROR_INVALID);
    EXPECT_EQ(commands.size(), n);
}
TEST_F(SdioFunctions, R5FailureLeavesCallerOutputUnchangedAndRetainsSession) {
    Activate();
    r5_error = true;
    uint8_t value = 0xa5U;
    EXPECT_EQ(nx_sdio_io_read_byte(&port, 0U, 9U, &value, ticks + 10000U),
              NX_ERROR_IO);
    EXPECT_EQ(value, 0xa5U);
    EXPECT_NE(owner.config, nullptr);
}
TEST_F(SdioFunctions, FailedFunctionReadyDoesNotPretendToUndoEnable) {
    Activate();
    hold_ready = true;
    EXPECT_EQ(nx_sdio_io_enable(&port, 1U, true, ticks + 10000U),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(card[0][2], 2U);
    EXPECT_NE(owner.config, nullptr);
}
TEST_F(SdioFunctions,
       OutputCannotOverlapCompleteOwnerOrItsImmutableConfiguration) {
    Activate();
    auto n = commands.size();
    EXPECT_EQ(nx_sdio_io_inspect(&port,
                                 reinterpret_cast<nx_sdio_io_info_t*>(&owner),
                                 ticks + 10000U),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_sdio_io_read_byte(&port, 0U, 9U,
                                   reinterpret_cast<uint8_t*>(&config),
                                   ticks + 10000U),
              NX_ERROR_INVALID);
    EXPECT_EQ(commands.size(), n);
}
TEST_F(SdioFunctions,
       CardRemovalInvalidatesWithoutImplicitReplacementOrCommands) {
    Activate();
    ASSERT_EQ(nx_block_port_media_removed(&block), NX_SUCCESS);
    auto n = commands.size();
    uint8_t v = 0U;
    EXPECT_EQ(nx_sdio_io_read_byte(&port, 0U, 9U, &v, ticks + 10000U),
              NX_ERROR_STATE);
    EXPECT_EQ(nx_sdio_io_stop(&port, ticks + 10000U), NX_SUCCESS);
    EXPECT_EQ(commands.size(), n);
    EXPECT_EQ(nx_gd32_sdio_function_close(&owner), NX_SUCCESS);
}
TEST_F(SdioFunctions,
       StopDisablesFunctionsAndInterruptsBeforeDeselectAndColdClose) {
    Activate();
    ASSERT_EQ(nx_sdio_io_enable(&port, 1U, true, ticks + 10000U), NX_SUCCESS);
    EXPECT_EQ(nx_sdio_io_stop(&port, ticks + 10000U), NX_SUCCESS);
    EXPECT_EQ(card[0][2], 0U);
    EXPECT_EQ(card[0][3], 0U);
    EXPECT_EQ(card[0][4], 0U);
    EXPECT_EQ(nx_gd32_sdio_function_close(&owner), NX_SUCCESS);
    EXPECT_EQ(owner.config, nullptr);
}
TEST_F(SdioFunctions, ComboCardsDoNotGainAnUnimplementedMemoryOrMmcSession) {
    Prepare();
    combo = true;
    EXPECT_EQ(nx_sdio_io_activate(&port, ticks + 10000U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_block_port_geometry(&block), nullptr);
}

extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t old{masked ? 1U : 0U};
    masked = true;
    return old;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t old) {
    masked = old.value != 0U;
}
TEST_F(SdioFunctions, PayloadLimitsAreCopiedWithoutMediaOrClockAccess) {
    port.ops = &nx_gd32_sdio_function_payload_ops;
    config.payload = &payload;
    config.max_blocks = 1U;
    config.max_unit_bytes = 512U;
    Prepare();
    const auto n = commands.size();
    const auto now = ticks;
    nx_sdio_io_limits_t limits{};
    ASSERT_EQ(nx_sdio_io_limits(&port, &limits), NX_SUCCESS);
    EXPECT_EQ(limits.max_blocks, 1U);
    EXPECT_EQ(limits.max_block_bytes, 512U);
    EXPECT_EQ(limits.buffer_alignment, 4U);
    EXPECT_EQ(limits.unit_bytes_multiple, 4U);
    EXPECT_TRUE(limits.power_of_two_block_bytes);
    EXPECT_TRUE(limits.power_of_two_byte_bytes);
    EXPECT_EQ(commands.size(), n);
    EXPECT_EQ(ticks, now);
}
TEST_F(SdioFunctions, AcceptedReadBorrowsWithoutIssuingBeforeCallerService) {
    Payload();
    const auto n = commands.size();
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(commands.size(), n);
    EXPECT_EQ(payload.active, &request);
    Finish();
    Result(NX_SUCCESS, 16U);
    EXPECT_EQ(data[0], 0x03020100U);
    EXPECT_EQ(data[3], 0x0f0e0d0cU);
    EXPECT_EQ(payload.active, nullptr);
}
TEST_F(SdioFunctions,
       ByteCount512IsEncodedAsZeroWithoutAnIndefiniteBlockCount) {
    Payload(false, 512U);
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    Finish();
    Result(NX_SUCCESS, 512U);
    auto p = std::find(commands.begin(), commands.end(), 53U);
    ASSERT_NE(p, commands.end());
    const auto argument = arguments[static_cast<size_t>(p - commands.begin())];
    EXPECT_EQ(argument & 511U, 0U);
    EXPECT_EQ(argument & (1U << 27U), 0U);
    EXPECT_EQ(data.back(), 0xfffefdfcU);
}
TEST_F(SdioFunctions, BlockModeRequiresTheReadBackExactFbrSize) {
    Payload();
    request.block_mode = true;
    EXPECT_EQ(nx_sdio_io_submit(&port, &request), NX_ERROR_STATE);
    ASSERT_EQ(nx_sdio_io_block_size(&port, 1U, 16U, ticks + 100000U),
              NX_SUCCESS);
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    Finish();
    Result(NX_SUCCESS, 16U);
}
TEST_F(SdioFunctions, WriteWaitsForR5ThenOneEntireBoundedFifoBatchAndCrc) {
    Payload(true);
    data[0] = 0xaabbccddU;
    data[1] = 0x12345678U;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    Finish();
    Result(NX_SUCCESS, 16U);
    EXPECT_EQ(card[1][0x1000], 0xddU);
    EXPECT_EQ(card[1][0x1004], 0x78U);
    EXPECT_FALSE(write_aborted_early);
    EXPECT_FALSE(masked);
}
TEST_F(SdioFunctions,
       UnprovedShortTailsAndWrongDirectionRejectBeforeBorrowOrCommand) {
    Payload();
    const auto n = commands.size();
    for (uint16_t bytes : std::array<uint16_t, 3>{1U, 2U, 3U}) {
        request.unit_bytes = bytes;
        EXPECT_EQ(nx_sdio_io_submit(&port, &request), NX_ERROR_INVALID);
        EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    }
    request.unit_bytes = 16U;
    request.write = true;
    EXPECT_EQ(nx_sdio_io_submit(&port, &request), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(payload.active, nullptr);
    EXPECT_EQ(commands.size(), n);
}
TEST_F(SdioFunctions,
       CompleteRequestAndCapacityMustBeIndependentAndNonwrapping) {
    Payload();
    const auto n = commands.size();
    request.data_bytes = SIZE_MAX;
    EXPECT_EQ(nx_sdio_io_submit(&port, &request), NX_ERROR_INVALID);
    request.data_bytes = sizeof(request);
    request.data = &request;
    EXPECT_EQ(nx_sdio_io_submit(&port, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(commands.size(), n);
}
TEST_F(SdioFunctions, ReadCrcErrorPublishesNoConfirmedUnit) {
    Payload();
    data_crc = true;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    Finish();
    Result(NX_ERROR_IO, 0U);
}
TEST_F(SdioFunctions,
       CancelBeforeFirstServiceSettlesWithoutCmd53OrPayloadAccess) {
    Payload();
    const auto n = commands.size();
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    ASSERT_EQ(nx_sdio_io_cancel(&port, &request), NX_SUCCESS);
    Finish();
    Result(NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(std::find(commands.begin() + static_cast<std::ptrdiff_t>(n),
                        commands.end(), 53U),
              commands.end());
}
TEST_F(SdioFunctions, ActiveWriteCancellationCannotDisableAStillBusyBlock) {
    Payload(true);
    hold_completion = true;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    ASSERT_EQ(nx_sdio_io_cancel(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_sdio_io_stop(&port, ticks + 100000U), NX_ERROR_BUSY);
    EXPECT_FALSE(write_aborted_early);
    hold_completion = false;
    complete_data();
    Finish();
    Result(NX_ERROR_CANCELLED, 0U);
}
TEST_F(SdioFunctions,
       RemovalRetainsReadBorrowUntilActualHostDrainThenNeverTouchesIt) {
    Payload(false, 512U);
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    ASSERT_EQ(nx_block_port_media_removed(&block), NX_SUCCESS);
    Finish();
    Result(NX_ERROR_IO, 0U);
    EXPECT_EQ(payload.active, nullptr);
    const auto copy = data;
    nx_sdio_io_service(&port);
    EXPECT_EQ(data, copy);
}
TEST_F(SdioFunctions, TimeoutAndFailedDrainKeepTheSameBorrowUntilRetry) {
    Payload(false, 512U);
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    hold_drain = true;
    ticks = request.base.deadline;
    nx_sdio_io_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(payload.active, &request);
    hold_drain = false;
    Finish();
    Result(NX_ERROR_TIMEOUT, 0U);
}
TEST_F(SdioFunctions, FirstObservedErrorSurvivesLaterCancellation) {
    Payload();
    data_crc = true;
    hold_drain = true;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    ASSERT_EQ(nx_sdio_io_cancel(&port, &request), NX_SUCCESS);
    hold_drain = false;
    Finish();
    Result(NX_ERROR_IO, 0U);
}
TEST_F(SdioFunctions, ObservedHostResetPermanentlyRetainsTheLiveRequest) {
    EXPECT_EXIT(
        {
            Payload(false, 512U);
            if (nx_sdio_io_submit(&port, &request) != NX_SUCCESS)
                _Exit(1);
            nx_sdio_io_service(&port);
            rcu[0x24U / 4U] = RCU_APB2RST_SDIORST;
            regs = {};
            nx_sdio_io_service(&port);
            if (nx_request_state(&request.base) != NX_REQUEST_QUARANTINED)
                _Exit(2);
            rcu[0x24U / 4U] = 0U;
            regs[0] = SDIO_POWER_ON;
            regs[1] = SDIO_CLKCTL_CLKEN | 238U;
            nx_sdio_io_service(&port);
            if (nx_request_state(&request.base) != NX_REQUEST_QUARANTINED ||
                payload.active != &request ||
                nx_gd32_sdio_function_close(&owner) != NX_ERROR_BUSY)
                _Exit(3);
            _Exit(0);
        },
        testing::ExitedWithCode(0), "");
}

TEST_F(SdioFunctions,
       RefusedInitialW1cCannotAuthorizeACommandUsingOldCrcFlags) {
    Payload();
    regs[0x34U / 4U] |= SDIO_STAT_DTEND | SDIO_STAT_DTBLKEND;
    refuse_clear_once = true;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    Finish();
    Result(NX_ERROR_IO, 0U);
    EXPECT_EQ(std::find(commands.begin(), commands.end(), 53U), commands.end());
}
TEST_F(SdioFunctions, QueuedTxDataRetainsBorrowEvenWhenRunAndDat0LookIdle) {
    Payload(true);
    hold_completion = stalled_tx_queue = true;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    ASSERT_EQ(nx_sdio_io_cancel(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(payload.active, &request);
    EXPECT_FALSE(write_aborted_early);
    stalled_tx_queue = hold_completion = false;
    complete_data();
    Finish();
    Result(NX_ERROR_CANCELLED, 0U);
}
TEST_F(SdioFunctions, DomainLostWithinProgressIsLatchedBeforeWithdrawalMmio) {
    EXPECT_EXIT(
        {
            Payload(false, 512U);
            if (nx_sdio_io_submit(&port, &request) != NX_SUCCESS)
                _Exit(1);
            lose_gate_after_fifo = true;
            nx_sdio_io_service(&port);
            if (inaccessible_sdio_accesses != 0U)
                _Exit(2);
            if (!payload.history_lost || payload.active != &request ||
                nx_request_state(&request.base) != NX_REQUEST_QUARANTINED)
                _Exit(3);
            rcu[0x44U / 4U] |= RCU_APB2EN_SDIOEN;
            regs = {};
            regs[0] = SDIO_POWER_ON;
            regs[1] = SDIO_CLKCTL_CLKEN | 238U;
            nx_sdio_io_service(&port);
            if (nx_request_state(&request.base) != NX_REQUEST_QUARANTINED ||
                payload.active != &request ||
                nx_gd32_sdio_function_close(&owner) != NX_ERROR_BUSY)
                _Exit(4);
            _Exit(0);
        },
        testing::ExitedWithCode(0), "");
}

TEST_F(SdioFunctions, ByteLengthLimitsPredictNonPowerOfTwoWordRejection) {
    Payload();
    nx_sdio_io_limits_t limits{};
    ASSERT_EQ(nx_sdio_io_limits(&port, &limits), NX_SUCCESS);
    ASSERT_EQ(limits.unit_bytes_multiple, 4U);
    EXPECT_TRUE(limits.power_of_two_byte_bytes);
    const auto before = commands.size();
    request.unit_bytes = 12U;
    EXPECT_EQ(nx_sdio_io_submit(&port, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(payload.active, nullptr);
    EXPECT_EQ(commands.size(), before);
}

TEST_F(SdioFunctions, FailedRcaActivationStopsUsingOnlyThePreselectionIoReset) {
    Prepare();
    fail_command_once = 3U;
    ASSERT_EQ(nx_sdio_io_activate(&port, ticks + 100000U), NX_ERROR_IO);
    ASSERT_EQ(owner.host.rca, 0U);
    EXPECT_EQ(nx_sdio_io_stop(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(illegal_unselected_commands, 0U);
    EXPECT_EQ(owner.host.state, NX_BLOCK_STOPPED);
    EXPECT_EQ(nx_gd32_sdio_function_close(&owner), NX_SUCCESS);
}
TEST_F(SdioFunctions, LostSelectionResponseDoesNotAssumeReselectWillRespond) {
    Prepare();
    fail_command_once = 7U;
    ASSERT_EQ(nx_sdio_io_activate(&port, ticks + 100000U), NX_ERROR_IO);
    ASSERT_TRUE(card_selected);
    const auto before = commands.size();
    EXPECT_EQ(nx_sdio_io_stop(&port, ticks + 100000U), NX_SUCCESS);
    unsigned resets = 0U;
    for (size_t i = before; i < commands.size(); ++i) {
        if (commands[i] == 52U && ((arguments[i] >> 9U) & 0x1ffffU) == 6U &&
            (arguments[i] & 0x80000008U) == 0x80000008U)
            ++resets;
        EXPECT_NE(commands[i], 7U);
    }
    EXPECT_EQ(resets, 1U);
    EXPECT_FALSE(card_selected);
    EXPECT_EQ(illegal_unselected_commands, 0U);
}
TEST_F(SdioFunctions, FailedResetResponseKeepsThePartialActivationOwner) {
    Prepare();
    fail_command_once = 3U;
    ASSERT_EQ(nx_sdio_io_activate(&port, ticks + 100000U), NX_ERROR_IO);
    r5_error = true;
    EXPECT_EQ(nx_sdio_io_stop(&port, ticks + 100000U), NX_ERROR_IO);
    EXPECT_NE(owner.config, nullptr);
    EXPECT_TRUE(owner.host.protocol_started);
    r5_error = false;
    EXPECT_EQ(nx_sdio_io_stop(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(illegal_unselected_commands, 0U);
}

TEST_F(SdioFunctions, BlockCommandsRequireTheCurrentCardsSmbCapability) {
    card[0][8] = 0U;
    Payload();
    const auto before = commands.size();
    EXPECT_EQ(nx_sdio_io_block_size(&port, 1U, 16U, ticks + 100000U),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(commands.size(), before);
    request.block_mode = true;
    EXPECT_EQ(nx_sdio_io_submit(&port, &request), NX_ERROR_STATE);
    request.block_mode = false;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    Finish();
    Result(NX_SUCCESS, 16U);
}
TEST_F(SdioFunctions, ANewSessionCannotReuseThePreviousCardsBlockSizeReceipt) {
    Payload();
    ASSERT_EQ(nx_sdio_io_block_size(&port, 1U, 16U, ticks + 100000U),
              NX_SUCCESS);
    ASSERT_EQ(nx_sdio_io_stop(&port, ticks + 100000U), NX_SUCCESS);
    card[0][8] = 0U;
    ASSERT_EQ(nx_sdio_io_activate(&port, ticks + 100000U), NX_SUCCESS);
    ASSERT_EQ(nx_sdio_io_enable(&port, 1U, true, ticks + 100000U), NX_SUCCESS);
    request.block_mode = true;
    EXPECT_EQ(nx_sdio_io_submit(&port, &request), NX_ERROR_STATE);
}
TEST_F(SdioFunctions, FinalCommandClearCannotPublishSuccessAfterItsDeadline) {
    Payload();
    expire_on_final_clear = true;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    Finish();
    Result(NX_ERROR_TIMEOUT, 0U);
}
TEST_F(SdioFunctions, DomainLossAtFinalCommandClearCannotPublishSettlement) {
    EXPECT_EXIT(
        {
            Payload();
            lose_gate_on_final_clear = true;
            if (nx_sdio_io_submit(&port, &request) != NX_SUCCESS)
                _Exit(1);
            nx_sdio_io_service(&port);
            hardware();
            if (!payload.history_lost || payload.active != &request ||
                nx_request_state(&request.base) != NX_REQUEST_QUARANTINED ||
                inaccessible_sdio_accesses != 0U)
                _Exit(2);
            _Exit(0);
        },
        testing::ExitedWithCode(0), "");
}
TEST_F(SdioFunctions, CancellationIsNotReplacedByAnErrorWhileDraining) {
    Payload(false, 512U);
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    ASSERT_EQ(nx_sdio_io_cancel(&port, &request), NX_SUCCESS);
    hold_drain = data_crc = true;
    nx_sdio_io_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    hold_drain = false;
    Finish();
    Result(NX_ERROR_CANCELLED, 0U);
}
TEST_F(SdioFunctions, RemovalCannotReturnAHostWithQueuedTransmitFifoWords) {
    Payload(true);
    hold_completion = stalled_tx_queue = true;
    ASSERT_EQ(nx_sdio_io_submit(&port, &request), NX_SUCCESS);
    nx_sdio_io_service(&port);
    ASSERT_EQ(nx_block_port_media_removed(&block), NX_SUCCESS);
    nx_sdio_io_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(payload.active, &request);
    EXPECT_NE(regs[0x34U / 4U] & SDIO_STAT_TXDTVAL, 0U);
    stalled_tx_queue = hold_completion = false;
    complete_data();
    Finish();
    Result(NX_ERROR_IO, 0U);
    EXPECT_EQ(nx_block_port_state(&block), NX_BLOCK_UNCERTAIN);
}

TEST_F(SdioFunctions, ARefusedCommandFlagClearCannotReuseAnOldR5Response) {
    Activate();
    ASSERT_EQ(nx_sdio_io_enable(&port, 1U, true, ticks + 100000U), NX_SUCCESS);
    hardware(); /* Commit the previous command's completed W1C store. */
    const auto before = commands.size();
    regs[0x34U / 4U] |= SDIO_STAT_CMDRECV;
    regs[0x10U / 4U] = 52U;
    regs[0x14U / 4U] = 0x55U;
    refuse_command_clear_once = true;
    uint8_t byte = 0xa5U;
    EXPECT_EQ(nx_sdio_io_read_byte(&port, 1U, 0x1000U, &byte, ticks + 100000U),
              NX_ERROR_IO);
    EXPECT_EQ(byte, 0xa5U);
    EXPECT_EQ(commands.size(), before);
}
