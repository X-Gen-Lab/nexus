/**
 * \file            sdio_test.cpp
 * \brief           SDHC command, CRC, bounded borrow and withdrawal contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_sdio.h"
#include "nexus/arch/arch.h"
#include "sdio.h"
#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <vector>
namespace {
std::array<uint32_t, 64> regs, port_c, port_d;
std::array<uint32_t, 256> rcu;
std::vector<unsigned> commands;
std::vector<uint32_t> arguments, transmitted;
bool write_transfer, open_transfer, hold_program, hold_tx, card_protected;
bool write_class, stb_at_end, stb_early;
unsigned card_state, programming_polls, card_width;
bool scr_transfer, four_bit_supported, app_command, reject_bus_width;
bool hold_bus_width, lose_host_in_fifo;
bool missing_final_crc, idle_before_late_crc, premature_tx_end;
bool expire_width_write, misread_width_once;
bool gate_off_on_dsm_disable, gate_off_on_final_clear;
unsigned inaccessible_accesses;
bool stop_range_error, range_in_status, range_seen, hold_dat0;
uint32_t width_shadow;
uint32_t* previous;
uint32_t previous_value, previous_address;
unsigned fifo_words, fifo_index;
bool ready, privileged, isr, masked, stalled_time, command_timeout, command_crc,
    data_crc, missing_block_end, stuck_active, hold_oscillator;
bool version1, sdsc, card_standby, hold_pads, hold_host_clock, bad_csd,
    hold_gate;
unsigned timeout_command;
unsigned late_crc_reads;
bool hold_flags, advance_clock_stop;
nx_time_us_t ticks;
constexpr unsigned gate = 0x44U / 4U;
void hardware() {
    if (previous == &regs[0x80U / 4U] && fifo_words) {
        if (write_transfer)
            transmitted.push_back(*previous);
        --fifo_words;
        ++fifo_index;
        if (lose_host_in_fifo) {
            lose_host_in_fifo = false;
            rcu[gate] &= ~static_cast<uint32_t>(RCU_APB2EN_SDIOEN);
        }
        regs[0x30U / 4U] = fifo_words * 4U;
        if (fifo_words && fifo_index % 128U == 0U && !missing_block_end)
            regs[0x34U / 4U] |= SDIO_STAT_DTBLKEND;
        if (!fifo_words) {
            regs[0x34U / 4U] &=
                ~static_cast<uint32_t>(SDIO_STAT_RXDTVAL | SDIO_STAT_RXRUN |
                                       SDIO_STAT_TXDTVAL | SDIO_STAT_TXRUN);
            regs[0x34U / 4U] |= SDIO_STAT_DTEND;
            if (!missing_block_end && !missing_final_crc && !late_crc_reads)
                regs[0x34U / 4U] |= SDIO_STAT_DTBLKEND;
            if (late_crc_reads && !idle_before_late_crc)
                regs[0x34U / 4U] |= SDIO_STAT_RXRUN;
            if (data_crc)
                regs[0x34U / 4U] |= SDIO_STAT_DTCRCERR;
            if (stb_at_end)
                regs[0x34U / 4U] |= SDIO_STAT_STBITE;
            if (write_transfer) {
                card_state = open_transfer ? 6U : 7U;
                programming_polls = 3U;
                port_c[0x10U / 4U] &= ~static_cast<uint32_t>(GPIO_PIN_8);
            } else
                card_state = open_transfer ? 5U : 4U;
            regs[0x2cU / 4U] &= ~static_cast<uint32_t>(SDIO_DATACTL_DATAEN);
        }
    }
    if (previous && *previous != previous_value) {
        if (previous_address == SDIO + 0x38U) {
            if (!hold_flags)
                regs[0x34U / 4U] &= ~*previous;
            if (gate_off_on_final_clear && *previous == 0x7ffU) {
                gate_off_on_final_clear = false;
                rcu[gate] &= ~static_cast<uint32_t>(RCU_APB2EN_SDIOEN);
            }
            *previous = 0U;
        }
        if (previous_address == SDIO + 4U && expire_width_write &&
            (*previous & SDIO_CLKCTL_BUSMODE) == SDIO_BUSMODE_4BIT) {
            expire_width_write = false;
            ticks += 200000U;
        }
        if (previous_address == RCU_BASE + 0x44U && hold_gate)
            *previous = previous_value;
        if (previous_address == SDIO + 4U && advance_clock_stop &&
            (previous_value & SDIO_CLKCTL_CLKEN) &&
            !(*previous & SDIO_CLKCTL_CLKEN))
            ticks += 2000000U;
        if (previous_address == RCU_BASE + 0xccU &&
            (*previous & RCU_ADDINT_IRC48MSTBIC))
            *previous &= ~static_cast<uint32_t>(RCU_ADDINT_IRC48MSTBIC |
                                                RCU_ADDINT_IRC48MSTBIF);
        if (previous_address == SDIO + 4U && hold_bus_width)
            *previous &= ~static_cast<uint32_t>(SDIO_CLKCTL_BUSMODE);
        if (previous_address == SDIO + 4U && hold_host_clock)
            *previous &= ~static_cast<uint32_t>(SDIO_CLKCTL_CLKEN);
        if ((previous_address == GPIOC || previous_address == GPIOD) &&
            hold_pads)
            *previous = previous_value;
        if (previous_address == SDIO + 0x2cU &&
            !(*previous & SDIO_DATACTL_DATAEN)) {
            if (gate_off_on_dsm_disable) {
                gate_off_on_dsm_disable = false;
                rcu[gate] &= ~static_cast<uint32_t>(RCU_APB2EN_SDIOEN);
            }
            if (!stuck_active)
                regs[0x34U / 4U] &=
                    ~static_cast<uint32_t>(SDIO_STAT_RXRUN | SDIO_STAT_TXRUN);
        }
        if (previous_address == SDIO + 0xcU &&
            (*previous & SDIO_CMDCTL_CSMEN)) {
            const unsigned cmd = *previous & 63U;
            commands.push_back(cmd);
            const uint32_t arg = regs[2];
            arguments.push_back(arg);
            regs[0x10U / 4U] = cmd;
            regs[0x14U / 4U] = 0U;
            if (cmd == 0U) {
                card_standby = true;
                card_state = 0U;
                card_width = 1U;
            }
            if (cmd == 8U)
                regs[0x14U / 4U] = version1 ? 0x55U : 0x1aaU;
            if (cmd == 55U)
                regs[0x14U / 4U] = app_command ? 1U << 5U : 0U;
            if (cmd == 6U) {
                if (reject_bus_width || !four_bit_supported || arg != 2U ||
                    commands.size() < 2U ||
                    commands[commands.size() - 2U] != 55U)
                    regs[0x14U / 4U] = 1U << 22U;
                else
                    card_width = 4U;
            }
            if (cmd == 41U)
                regs[0x14U / 4U] = 0x80300000U | (sdsc ? 0U : 1U << 30U);
            if (cmd == 3U) {
                regs[0x14U / 4U] = 0x12340000U;
                card_state = 3U;
            }
            if (cmd == 9U) {
                regs[0x14U / 4U] = bad_csd ? 0U : 1U << 30U;
                regs[0x18U / 4U] = (9U << 16U) | (write_class ? 1U << 24U : 0U);
                regs[0x1cU / 4U] = 3U << 16U;
                regs[0x20U / 4U] = card_protected ? 0x3000U : 0U;
            }
            if (cmd == 7U) {
                card_standby = arg == 0U;
                card_state = card_standby ? 3U : 4U;
            }
            if (cmd == 13U) {
                if (card_state == 7U && !hold_program && programming_polls &&
                    --programming_polls == 0U) {
                    card_state = 4U;
                    if (!hold_dat0)
                        port_c[0x10U / 4U] |= GPIO_PIN_8;
                }
                regs[0x14U / 4U] =
                    ((card_state == 3U || card_state == 4U) ? 1U << 8U : 0U) |
                    (card_state << 9U);
                if (range_seen && range_in_status) {
                    range_in_status = false;
                    regs[0x14U / 4U] |= UINT32_C(0x80000000);
                }
            }
            if (cmd == 12U) {
                if (card_state == 5U || card_state == 6U) {
                    open_transfer = false;
                    card_state = write_transfer ? 7U : 4U;
                    programming_polls = write_transfer ? 3U : 0U;
                } else
                    regs[0x14U / 4U] |= 1U << 22U;
                card_standby = false;
                if (stop_range_error) {
                    range_seen = true;
                    regs[0x14U / 4U] |= UINT32_C(0x80000000);
                }
            }
            if (cmd == 17U || cmd == 18U || cmd == 24U || cmd == 25U ||
                cmd == 51U) {
                scr_transfer = cmd == 51U;
                write_transfer = cmd == 24U || cmd == 25U;
                open_transfer = cmd == 18U || cmd == 25U;
                card_state = write_transfer ? 6U : 5U;
                fifo_words = regs[0x28U / 4U] / 4U;
                fifo_index = 0U;
                regs[0x30U / 4U] = fifo_words * 4U;
                if (!write_transfer)
                    regs[0x34U / 4U] |= SDIO_STAT_RXDTVAL | SDIO_STAT_RXRUN;
            }
            if (command_timeout || cmd == timeout_command)
                regs[0x34U / 4U] |= SDIO_STAT_CMDTMOUT;
            else if (command_crc)
                regs[0x34U / 4U] |= SDIO_STAT_CCRCERR;
            else
                regs[0x34U / 4U] |= (*previous & SDIO_CMDCTL_CMDRESP)
                                        ? SDIO_STAT_CMDRECV
                                        : SDIO_STAT_CMDSEND;
            *previous &= ~static_cast<uint32_t>(SDIO_CMDCTL_CSMEN);
        }
    }
    if (write_transfer && fifo_words &&
        (regs[0x2cU / 4U] & SDIO_DATACTL_DATAEN)) {
        regs[0x34U / 4U] |= SDIO_STAT_TXRUN;
        if (!hold_tx)
            regs[0x34U / 4U] |= SDIO_STAT_TFH | SDIO_STAT_TFE;
        if (premature_tx_end) {
            regs[0x34U / 4U] |= SDIO_STAT_DTEND;
            regs[0x34U / 4U] &= ~static_cast<uint32_t>(SDIO_STAT_TXRUN);
            regs[0x30U / 4U] = 0U;
        }
    }
    if (stb_early && fifo_words)
        regs[0x34U / 4U] |= SDIO_STAT_STBITE;
    if ((rcu[0xc0U / 4U] & RCU_ADDCTL_IRC48MEN) && !hold_oscillator) {
        if (!(rcu[0xc0U / 4U] & RCU_ADDCTL_IRC48MSTB))
            rcu[0xccU / 4U] |= RCU_ADDINT_IRC48MSTBIF;
        rcu[0xc0U / 4U] |= RCU_ADDCTL_IRC48MSTB;
    } else
        rcu[0xc0U / 4U] &= ~static_cast<uint32_t>(RCU_ADDCTL_IRC48MSTB);
    previous = nullptr;
}
class GdSdio : public testing::Test {
  protected:
    nx_gd32_sdio_t owner{};
    nx_gd32_sdio_config_t config{65535U, 100000U, 1U, 1U, false};
    nx_block_port_t port{&nx_gd32_sdio_ops, &owner};
    std::array<uint32_t, 128> buffer{};
    void* cortex{MAP_FAILED};
    void SetUp() override {
        regs = {};
        port_c = {};
        port_d = {};
        rcu = {};
        commands.clear();
        arguments.clear();
        transmitted.clear();
        write_transfer = open_transfer = hold_program = hold_tx =
            card_protected = false;
        stb_at_end = stb_early = false;
        write_class = true;
        card_state = 0U;
        programming_polls = 0U;
        card_width = 1U;
        scr_transfer = reject_bus_width = hold_bus_width = lose_host_in_fifo =
            false;
        four_bit_supported = app_command = true;
        missing_final_crc = idle_before_late_crc = premature_tx_end = false;
        expire_width_write = misread_width_once = false;
        gate_off_on_dsm_disable = gate_off_on_final_clear = false;
        inaccessible_accesses = width_shadow = 0U;
        stop_range_error = range_in_status = range_seen = hold_dat0 = false;
        port_c[0x10U / 4U] = GPIO_PIN_8;
        previous = nullptr;
        previous_value = previous_address = 0U;
        fifo_words = fifo_index = late_crc_reads = 0U;
        ready = privileged = true;
        isr = masked = stalled_time = command_timeout = command_crc = data_crc =
            missing_block_end = stuck_active = hold_oscillator = version1 =
                sdsc = false;
        card_standby = true;
        hold_pads = hold_host_clock = bad_csd = hold_gate = false;
        timeout_command = 64U;
        hold_flags = advance_clock_stop = false;
        ticks = 10U;
        rcu[0x30U / 4U] = RCU_AHB1EN_PCEN | RCU_AHB1EN_PDEN;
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
        ASSERT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_SUCCESS);
    }
    void Activate() {
        Prepare();
        ASSERT_EQ(nx_block_port_activate(&port, ticks + 100000U), NX_SUCCESS);
    }
};
} /* namespace */
extern "C" volatile uint32_t* nx_gd_sdio_test_register(uint32_t address) {
    hardware();
    previous_address = address;
    if (address >= SDIO && address < SDIO + sizeof(regs)) {
        if (!(rcu[gate] & RCU_APB2EN_SDIOEN)) {
            ++inaccessible_accesses;
            static uint32_t inaccessible;
            inaccessible = 0U;
            previous = nullptr;
            return &inaccessible;
        }
        previous = &regs[(address - SDIO) / 4U];
        if (address == SDIO + 4U && misread_width_once &&
            (regs[1] & SDIO_CLKCTL_BUSMODE) == SDIO_BUSMODE_4BIT) {
            misread_width_once = false;
            width_shadow =
                regs[1] & ~static_cast<uint32_t>(SDIO_CLKCTL_BUSMODE);
            previous = &width_shadow;
        }
        if (address == SDIO + 0x34U && late_crc_reads && !fifo_words &&
            (regs[0x34U / 4U] & SDIO_STAT_DTEND) && --late_crc_reads == 0U) {
            regs[0x34U / 4U] |= SDIO_STAT_DTBLKEND;
            regs[0x34U / 4U] &= ~static_cast<uint32_t>(SDIO_STAT_RXRUN);
        }
        if (address == SDIO + 0x80U && !write_transfer)
            *previous =
                scr_transfer
                    ? (fifo_index == 0U
                           ? (four_bit_supported ? 0x00000502U : 0x00000102U)
                           : 0U)
                    : 0xa5000000U + fifo_index;
    } else if (address >= GPIOC && address < GPIOC + sizeof(port_c))
        previous = &port_c[(address - GPIOC) / 4U];
    else if (address >= GPIOD && address < GPIOD + sizeof(port_d))
        previous = &port_d[(address - GPIOD) / 4U];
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
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t saved{masked ? 1U : 0U};
    masked = true;
    return saved;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t saved) {
    masked = saved.value != 0U;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    hardware();
    if (!stalled_time)
        ++ticks;
    return ticks;
}
TEST_F(GdSdio, PreparationDoesNotProbeMediaOrPublishGeometry) {
    Prepare();
    EXPECT_TRUE(commands.empty());
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_STOPPED);
    EXPECT_EQ(regs[0x3cU / 4U], 0U);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio, ExplicitSdHCDiscoveryPublishesReadOnlyGeometry) {
    Activate();
    const auto* g = nx_block_port_geometry(&port);
    ASSERT_NE(g, nullptr);
    EXPECT_EQ(g->block_bytes, 512U);
    EXPECT_EQ(g->block_count, 4096U);
    EXPECT_FALSE(g->writable);
    EXPECT_EQ(commands, (std::vector<unsigned>{0, 8, 55, 41, 2, 3, 9, 7, 13}));
}
TEST_F(GdSdio, OneCmd17ReadsExactlyOneSectorAndConfirmsCardReady) {
    Activate();
    auto result = nx_block_port_read(&port, 3U, buffer.data(), sizeof(buffer),
                                     1U, ticks + 100000U);
    EXPECT_EQ(result.result, NX_SUCCESS);
    EXPECT_EQ(result.completed_blocks, 1U);
    EXPECT_EQ(buffer.front(), 0xa5000000U);
    EXPECT_EQ(buffer.back(), 0xa500007fU);
    EXPECT_EQ(fifo_words, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_READY);
}
TEST_F(GdSdio, UnsupportedWriteDoesNotSendAnyCommand) {
    Activate();
    auto before = commands.size();
    EXPECT_EQ(nx_block_port_write(&port, 0, buffer.data(), sizeof(buffer), 1,
                                  ticks + 1000)
                  .result,
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(commands.size(), before);
}
TEST_F(GdSdio,
       RejectsShortMisalignedWrappedAliasedAndOutOfRangeBuffersBeforeCommand) {
    Activate();
    const auto before = commands.size();
    for (auto* bad :
         {static_cast<void*>(reinterpret_cast<uint8_t*>(buffer.data()) + 1),
          static_cast<void*>(&owner), static_cast<void*>(&config),
          reinterpret_cast<void*>(SDIO),
          reinterpret_cast<void*>(UINTPTR_MAX - 3U)})
        EXPECT_EQ(
            nx_block_port_read(&port, 0, bad, 512, 1, ticks + 1000).result,
            NX_ERROR_INVALID);
    EXPECT_EQ(nx_block_port_read(&port, 0, buffer.data(), 511, 1, ticks + 1000)
                  .result,
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_block_port_read(&port, 4096U, buffer.data(), 512, 1, ticks + 1000)
            .result,
        NX_ERROR_INVALID);
    EXPECT_EQ(nx_block_port_read(&port, 0, buffer.data(), 512, 2, ticks + 1000)
                  .result,
              NX_ERROR_INVALID);
    EXPECT_EQ(commands.size(), before);
}
TEST_F(GdSdio, CommandCrcNeverPublishesGeometryOrPretendsAbsentCard) {
    Prepare();
    command_crc = true;
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
}
TEST_F(GdSdio, DataCrcDoesNotConfirmTheChangedSector) {
    Activate();
    data_crc = true;
    auto r =
        nx_block_port_read(&port, 0, buffer.data(), 512, 1, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_IO);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
}
TEST_F(GdSdio, CounterZeroWithoutBlockCrcReceiptCannotConfirmSector) {
    Activate();
    missing_block_end = true;
    auto r =
        nx_block_port_read(&port, 0, buffer.data(), 512, 1, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(r.completed_blocks, 0U);
}
TEST_F(GdSdio,
       TimeoutIsNotRemovalAndStopRetainsClockWhenCommandCannotWithdraw) {
    Activate();
    command_timeout = true;
    EXPECT_EQ(nx_block_port_sync(&port, ticks + 100000), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_ERROR_TIMEOUT);
    EXPECT_NE(owner.config, nullptr);
    EXPECT_NE(rcu[gate] & RCU_APB2EN_SDIOEN, 0U);
}
TEST_F(GdSdio,
       ExplicitExternallyDebouncedRemovalInvalidatesAndAllowsHostDrain) {
    Activate();
    EXPECT_EQ(nx_block_port_media_removed(&port), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_read(&port, 0, buffer.data(), 512, 1, ticks + 1000)
                  .result,
              NX_ERROR_STATE);
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 1000), NX_ERROR_STATE);
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 1000), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio, StopDeselectsTheExactCardThenCloseReleasesOnlyOwnedGates) {
    Activate();
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 10000), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_STOPPED);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
    EXPECT_EQ(rcu[gate] & RCU_APB2EN_SDIOEN, 0U);
    EXPECT_EQ(rcu[0x30U / 4U] & (RCU_AHB1EN_PCEN | RCU_AHB1EN_PDEN),
              RCU_AHB1EN_PCEN | RCU_AHB1EN_PDEN);
    EXPECT_EQ(owner.config, nullptr);
}
TEST_F(GdSdio, SdsCAndVersionOneDoNotFallBackToAnotherProtocol) {
    Prepare();
    sdsc = true;
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_media_removed(&port), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 10000), NX_SUCCESS);
    version1 = true;
    sdsc = false;
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000),
              NX_ERROR_UNSUPPORTED);
}
TEST_F(GdSdio, ContextRejectsBeforeHardwareAndNoHiddenWorkerOrDma) {
    isr = true;
    EXPECT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_ERROR_CONTEXT);
    EXPECT_TRUE(commands.empty());
    EXPECT_EQ(rcu[gate], 0U);
}
TEST_F(GdSdio, InfiniteDeadlineAndStalledClockCannotCreateAnUnboundedWait) {
    Prepare();
    EXPECT_EQ(nx_block_port_activate(&port, NX_DEADLINE_NEVER),
              NX_ERROR_INVALID);
    stalled_time = true;
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000), NX_ERROR_TIMEOUT);
}

TEST_F(GdSdio, FullCloseRestoresAColdHostThatCanBePreparedAndActivatedAgain) {
    Activate();
    ASSERT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
    EXPECT_EQ(regs[1], 0U);
    EXPECT_EQ(regs[0x2cU / 4U], 0U);
    EXPECT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U), NX_SUCCESS);
}
TEST_F(GdSdio, FailedSelectedPadReadbackCannotPublishInfrastructure) {
    hold_pads = true;
    EXPECT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_ERROR_IO);
    EXPECT_NE(owner.config, nullptr);
    hold_pads = false;
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio, PartialHostSetupStillOwnsAndCanWithdrawItsWrittenFields) {
    hold_host_clock = true;
    EXPECT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_ERROR_IO);
    hold_host_clock = false;
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
    EXPECT_EQ(regs[0], 0U);
    EXPECT_EQ(regs[1], 0U);
    EXPECT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_SUCCESS);
}
TEST_F(GdSdio, FullDeclaredCapacityMustNotWrapBeforeAnyCommand) {
    Activate();
    auto count = commands.size();
    EXPECT_EQ(nx_block_port_read(&port, 0U, buffer.data(), SIZE_MAX, 1U,
                                 ticks + 100000U)
                  .result,
              NX_ERROR_INVALID);
    EXPECT_EQ(commands.size(), count);
}

TEST_F(GdSdio, ExhaustedPioBudgetNeverConfirmsUnobservedFinalCrc) {
    config.poll_budget = 128U;
    Activate();
    data_crc = true;
    auto r = nx_block_port_read(&port, 0U, buffer.data(), sizeof(buffer), 1U,
                                ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
}
TEST_F(GdSdio, UnvalidatedCsdCannotBePromotedBySyncAndStandbyCanStillStop) {
    Prepare();
    bad_csd = true;
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U),
              NX_ERROR_UNSUPPORTED);
    ASSERT_NE(owner.rca, 0U);
    auto n = commands.size();
    EXPECT_EQ(nx_block_port_sync(&port, ticks + 100000U), NX_ERROR_STATE);
    EXPECT_EQ(commands.size(), n);
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio,
       LostSelectResponseDoesNotInventGeometryButStopObservesActualTransfer) {
    Prepare();
    timeout_command = 7U;
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    timeout_command = 64U;
    EXPECT_EQ(nx_block_port_sync(&port, ticks + 100000U), NX_ERROR_STATE);
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio, NeverAcquiredHostGateCanReleaseOnlyItsOscillatorAndMux) {
    hold_gate = true;
    EXPECT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_ERROR_IO);
    EXPECT_EQ(rcu[gate] & RCU_APB2EN_SDIOEN, 0U);
    hold_gate = false;
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
    EXPECT_EQ(owner.config, nullptr);
    EXPECT_EQ(rcu[0xc0U / 4U] & (RCU_ADDCTL_IRC48MEN | RCU_ADDCTL_CK48MSEL),
              0U);
}
TEST_F(GdSdio, ResetHeldPadsCannotBeReportedRestoredFromCoincidentalZeros) {
    hold_pads = true;
    EXPECT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_ERROR_IO);
    hold_pads = false;
    port_c = {};
    port_d = {};
    rcu[0x10U / 4U] = RCU_AHB1RST_PCRST;
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_ERROR_IO);
    EXPECT_NE(owner.config, nullptr);
    rcu[0x10U / 4U] = 0U;
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}

TEST_F(GdSdio, StuckOwnedStatusClearCannotClaimStopOrReleaseInfrastructure) {
    Activate();
    regs[0x34U / 4U] |= SDIO_STAT_DTTMOUT;
    hold_flags = true;
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 100000U), NX_ERROR_IO);
    EXPECT_NE(owner.config, nullptr);
    EXPECT_NE(rcu[gate] & RCU_APB2EN_SDIOEN, 0U);
    hold_flags = false;
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio, CloseDeadlineAfterClockDisableCanResumeTheColdReceipt) {
    Activate();
    advance_clock_stop = true;
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_ERROR_TIMEOUT);
    EXPECT_NE(owner.config, nullptr);
    EXPECT_EQ(regs[1] & SDIO_CLKCTL_CLKEN, 0U);
    advance_clock_stop = false;
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
    EXPECT_EQ(owner.config, nullptr);
}
TEST_F(GdSdio,
       PreexistingOscillatorReadyFlagIsPreservedWhileOwnedEventIsCleared) {
    rcu[0xccU / 4U] = RCU_ADDINT_IRC48MSTBIF;
    Prepare();
    ASSERT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
    EXPECT_NE(rcu[0xccU / 4U] & RCU_ADDINT_IRC48MSTBIF, 0U);
    rcu[0xccU / 4U] = 0U;
    ASSERT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_SUCCESS);
    ASSERT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
    EXPECT_EQ(rcu[0xccU / 4U] & RCU_ADDINT_IRC48MSTBIF, 0U);
}

TEST_F(GdSdio, ByteCounterEndMayPrecedeFinalCrcAndReceiveIdleObservation) {
    Activate();
    late_crc_reads = 3U;
    const auto result = nx_block_port_read(&port, 0U, buffer.data(),
                                           sizeof(buffer), 1U, ticks + 100000U);
    EXPECT_EQ(result.result, NX_SUCCESS);
    EXPECT_EQ(result.completed_blocks, 1U);
    EXPECT_EQ(late_crc_reads, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_READY);
}

TEST_F(GdSdio,
       SelectedWritableProfileUsesCmd24AndWaitsForProgrammingReadiness) {
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    Activate();
    ASSERT_NE(nx_block_port_geometry(&port), nullptr);
    EXPECT_TRUE(nx_block_port_geometry(&port)->writable);
    buffer[0] = 0x12345678U;
    const auto before = commands.size();
    const auto r = nx_block_port_write(&port, 3U, buffer.data(), sizeof(buffer),
                                       1U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_SUCCESS)
        << "status=" << regs[0x34U / 4U] << " ctl=" << regs[0x2cU / 4U]
        << " remaining=" << regs[0x30U / 4U] << " copied=" << transmitted.size()
        << " width=" << static_cast<unsigned>(owner.width);
    EXPECT_EQ(r.completed_blocks, 1U);
    ASSERT_EQ(transmitted.size(), 128U);
    EXPECT_EQ(transmitted[0], 0x12345678U);
    EXPECT_EQ(card_state, 4U);
    EXPECT_EQ(port_c[0x10U / 4U] & GPIO_PIN_8, GPIO_PIN_8);
    EXPECT_EQ(std::count(commands.begin() + static_cast<std::ptrdiff_t>(before),
                         commands.end(), 24U),
              1);
    EXPECT_GE(std::count(commands.begin() + static_cast<std::ptrdiff_t>(before),
                         commands.end(), 13U),
              3);
    EXPECT_EQ(std::count(commands.begin() + static_cast<std::ptrdiff_t>(before),
                         commands.end(), 12U),
              0);
}
TEST_F(GdSdio, CardProtectionAndMissingWriteClassDoNotGrantWriteAuthority) {
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    card_protected = true;
    Activate();
    ASSERT_NE(nx_block_port_geometry(&port), nullptr);
    EXPECT_FALSE(nx_block_port_geometry(&port)->writable);
    const auto before = commands.size();
    EXPECT_EQ(nx_block_port_write(&port, 0U, buffer.data(), sizeof(buffer), 1U,
                                  ticks + 10000U)
                  .result,
              NX_ERROR_PERMISSION);
    EXPECT_EQ(commands.size(), before);
}
TEST_F(GdSdio, TwoSectorReadUsesOneCmd18AndOneConfirmedCmd12) {
    config.max_blocks = 2U;
    Activate();
    std::array<uint32_t, 256> sectors{};
    const auto r = nx_block_port_read(&port, 3U, sectors.data(),
                                      sizeof(sectors), 2U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_SUCCESS);
    EXPECT_EQ(r.completed_blocks, 2U);
    EXPECT_EQ(sectors.back(), 0xa50000ffU);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 18U), 1);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 12U), 1);
    EXPECT_FALSE(open_transfer);
}
TEST_F(GdSdio, TwoSectorWriteUsesOneCmd25StopAndReadyBeforeConfirmation) {
    config.max_blocks = 2U;
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    Activate();
    std::array<uint32_t, 256> sectors{};
    sectors.back() = 0x87654321U;
    const auto r = nx_block_port_write(&port, 3U, sectors.data(),
                                       sizeof(sectors), 2U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_SUCCESS);
    EXPECT_EQ(r.completed_blocks, 2U);
    ASSERT_EQ(transmitted.size(), 256U);
    EXPECT_EQ(transmitted.back(), 0x87654321U);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 25U), 1);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 12U), 1);
    EXPECT_EQ(card_state, 4U);
}
TEST_F(GdSdio, AFailedWriteResponseNeverCopiesTheCallerPayloadToFifo) {
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    Activate();
    timeout_command = 24U;
    const auto r = nx_block_port_write(&port, 0U, buffer.data(), sizeof(buffer),
                                       1U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_TRUE(transmitted.empty());
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
}
TEST_F(GdSdio, WriteCrcErrorCannotConfirmAProgrammedSector) {
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    Activate();
    data_crc = true;
    const auto r = nx_block_port_write(&port, 0U, buffer.data(), sizeof(buffer),
                                       1U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_IO);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
}
TEST_F(GdSdio,
       ProgrammingTimeoutRetainsMediaResponsibilityWithoutReplayingData) {
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    Activate();
    hold_program = true;
    const auto r = nx_block_port_write(&port, 0U, buffer.data(), sizeof(buffer),
                                       1U, ticks + 10000U);
    EXPECT_EQ(r.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    const auto before = transmitted.size();
    hold_program = false;
    EXPECT_EQ(nx_block_port_sync(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(transmitted.size(), before);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 24U), 1);
}
TEST_F(GdSdio,
       LostStopResponseIsRepairedByObservedCardStateWithoutDuplicateStop) {
    config.max_blocks = 2U;
    Activate();
    std::array<uint32_t, 256> sectors{};
    timeout_command = 12U;
    const auto r = nx_block_port_read(&port, 0U, sectors.data(),
                                      sizeof(sectors), 2U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    timeout_command = 64U;
    EXPECT_EQ(nx_block_port_sync(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 12U), 1);
}
TEST_F(GdSdio, WholeMultiBlockExtentAndConfiguredCountRejectBeforeAnyCommand) {
    config.max_blocks = 2U;
    Activate();
    const auto before = commands.size();
    std::array<uint32_t, 384> sectors{};
    EXPECT_EQ(nx_block_port_read(&port, 0U, sectors.data(), sizeof(sectors), 3U,
                                 ticks + 1000U)
                  .result,
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_block_port_read(&port, 4095U, sectors.data(), sizeof(sectors),
                                 2U, ticks + 1000U)
                  .result,
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_block_port_read(&port, 0U, sectors.data(), 1023U, 2U, ticks + 1000U)
            .result,
        NX_ERROR_INVALID);
    EXPECT_EQ(commands.size(), before);
}

TEST_F(GdSdio, FourBitIsNegotiatedFromCrcVerifiedScrBeforeChangingTheHost) {
    config.bus_width = 4U;
    Activate();
    EXPECT_EQ(owner.width, 4U);
    EXPECT_EQ(card_width, 4U);
    EXPECT_EQ(regs[1] & SDIO_CLKCTL_BUSMODE, SDIO_BUSMODE_4BIT);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 51U), 1);
    auto selected = std::find(commands.begin(), commands.end(), 6U);
    ASSERT_NE(selected, commands.end());
    const auto i = static_cast<size_t>(selected - commands.begin());
    ASSERT_GT(i, 0U);
    EXPECT_EQ(commands[i - 1U], 55U);
    EXPECT_EQ(arguments[i - 1U], 0x12340000U);
    EXPECT_EQ(arguments[i], 2U);
}
TEST_F(GdSdio, ACardWithoutTheScrFourBitCapabilityDoesNotSilentlyFallBack) {
    config.bus_width = 4U;
    four_bit_supported = false;
    Prepare();
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(card_width, 1U);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 6U), 0);
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 100000U), NX_SUCCESS);
}
TEST_F(GdSdio, ARejectedBusWidthCommandNeverAuthorizesTheHostWidth) {
    config.bus_width = 4U;
    reject_bus_width = true;
    Prepare();
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(regs[1] & SDIO_CLKCTL_BUSMODE, 0U);
}
TEST_F(GdSdio, HostBusWidthReadbackFailureCannotPublishGeometryOrSyncReady) {
    config.bus_width = 4U;
    hold_bus_width = true;
    Prepare();
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_sync(&port, ticks + 100000U), NX_ERROR_STATE);
}
TEST_F(GdSdio, FourBitOwnsAllSixPadsAndRestoresOnlyTheirEntryFields) {
    config.bus_width = 4U;
    port_c[0] = 0x11111111U;
    port_c[0x24U / 4U] = 0x87654321U;
    const auto before = port_c;
    Activate();
    for (unsigned pin : {9U, 10U, 11U}) {
        EXPECT_EQ((port_c[0] >> (2U * pin)) & 3U, 2U);
        EXPECT_EQ((port_c[0x24U / 4U] >> (4U * (pin - 8U))) & 15U, 12U);
    }
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
    EXPECT_EQ(port_c, before);
}
TEST_F(GdSdio, FourBitPollingUsesThePublishedStbiteAfterDtendWorkaround) {
    config.bus_width = 4U;
    Activate();
    stb_at_end = true;
    const auto r = nx_block_port_read(&port, 0U, buffer.data(), sizeof(buffer),
                                      1U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_SUCCESS);
    EXPECT_EQ(r.completed_blocks, 1U);
}
TEST_F(GdSdio, AColdQueuedTransmitFifoIsForeignStateRatherThanAResetHost) {
    regs[0x34U / 4U] = SDIO_STAT_TXDTVAL;
    EXPECT_EQ(nx_gd32_sdio_prepare(&owner, &config), NX_ERROR_BUSY);
    EXPECT_NE(owner.config, nullptr);
    regs[0x34U / 4U] = 0U;
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio, HostResetDuringReadPermanentlyInvalidatesTheOldSession) {
    EXPECT_EXIT(
        {
            Activate();
            lose_host_in_fifo = true;
            if (nx_block_port_read(&port, 0U, buffer.data(), sizeof(buffer), 1U,
                                   ticks + 100000U)
                    .result != NX_ERROR_IO)
                _Exit(1);
            if (!owner.history_lost)
                _Exit(2);
            rcu[gate] |= RCU_APB2EN_SDIOEN;
            if (nx_block_port_sync(&port, ticks + 100000U) != NX_ERROR_IO ||
                nx_gd32_sdio_close(&owner) != NX_ERROR_IO || !owner.config)
                _Exit(3);
            _Exit(0);
        },
        testing::ExitedWithCode(0), "");
}

TEST_F(GdSdio, TheFirstBlockCrcCannotStandInForAnUnobservedFinalBlockCrc) {
    config.max_blocks = 2U;
    Activate();
    std::array<uint32_t, 256> sectors{};
    missing_final_crc = true;
    const auto r = nx_block_port_read(&port, 0U, sectors.data(),
                                      sizeof(sectors), 2U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
}
TEST_F(GdSdio, IdleAndEndCanStillRequireAFreshDelayedFinalBlockCrc) {
    config.max_blocks = 2U;
    Activate();
    std::array<uint32_t, 256> sectors{};
    idle_before_late_crc = true;
    late_crc_reads = 3U;
    const auto r = nx_block_port_read(&port, 0U, sectors.data(),
                                      sizeof(sectors), 2U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_SUCCESS);
    EXPECT_EQ(r.completed_blocks, 2U);
    EXPECT_EQ(late_crc_reads, 0U);
}
TEST_F(GdSdio, AStoppedTransmitterCannotConsumeMoreCallerDataBecauseTfhIsSet) {
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    Activate();
    premature_tx_end = true;
    const auto r = nx_block_port_write(&port, 0U, buffer.data(), sizeof(buffer),
                                       1U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_IO);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_TRUE(transmitted.empty());
}
TEST_F(GdSdio, AnExpiredWidthSettleRetainsARecoverableHostSwitchPhase) {
    config.bus_width = 4U;
    Prepare();
    expire_width_write = true;
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(regs[1] & SDIO_CLKCTL_BUSMODE, SDIO_BUSMODE_4BIT);
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio, ATransientWidthReadbackFailureCannotPoisonLaterColdWithdrawal) {
    config.bus_width = 4U;
    Prepare();
    misread_width_once = true;
    EXPECT_EQ(nx_block_port_activate(&port, ticks + 100000U), NX_ERROR_IO);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_sync(&port, ticks + 100000U), NX_ERROR_STATE);
    EXPECT_EQ(nx_block_port_stop(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_sdio_close(&owner), NX_SUCCESS);
}
TEST_F(GdSdio, QuiesceCannotTouchOrClaimZeroRegistersAfterItsOwnDomainIsLost) {
    EXPECT_EXIT(
        {
            Activate();
            regs[0x2cU / 4U] |= SDIO_DATACTL_DATAEN;
            regs[0x34U / 4U] |= SDIO_STAT_RXRUN;
            owner.transfer_pending = true;
            card_state = 5U;
            gate_off_on_dsm_disable = true;
            if (nx_block_port_stop(&port, ticks + 100000U) != NX_ERROR_IO)
                _Exit(1);
            if (!owner.history_lost || inaccessible_accesses)
                _Exit(2);
            _Exit(0);
        },
        testing::ExitedWithCode(0), "");
}
TEST_F(GdSdio, QuiesceFinalClearAlsoRechecksTheDomainBeforeZeroReadback) {
    EXPECT_EXIT(
        {
            Activate();
            hardware();
            regs[0x34U / 4U] |= SDIO_STAT_DTTMOUT;
            gate_off_on_final_clear = true;
            if (nx_block_port_stop(&port, ticks + 100000U) != NX_ERROR_IO)
                _Exit(1);
            if (!owner.history_lost || inaccessible_accesses)
                _Exit(2);
            _Exit(0);
        },
        testing::ExitedWithCode(0), "");
}

TEST_F(GdSdio, TheDocumentedLastReadOutOfRangeExceptionIncludesFinalStatus) {
    config.max_blocks = 2U;
    Activate();
    stop_range_error = range_in_status = true;
    std::array<uint32_t, 256> sectors{};
    const auto r = nx_block_port_read(&port, 4094U, sectors.data(),
                                      sizeof(sectors), 2U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_SUCCESS);
    EXPECT_EQ(r.completed_blocks, 2U);
}
TEST_F(GdSdio, AWriteNeverInheritsTheLastReadOutOfRangeException) {
    config.max_blocks = 2U;
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    Activate();
    stop_range_error = true;
    std::array<uint32_t, 256> sectors{};
    const auto r = nx_block_port_write(&port, 4094U, sectors.data(),
                                       sizeof(sectors), 2U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_IO);
    EXPECT_EQ(r.completed_blocks, 0U);
}
TEST_F(GdSdio, AReadAwayFromTheLastSectorStillRejectsOutOfRange) {
    config.max_blocks = 2U;
    Activate();
    stop_range_error = true;
    std::array<uint32_t, 256> sectors{};
    const auto r = nx_block_port_read(&port, 0U, sectors.data(),
                                      sizeof(sectors), 2U, ticks + 100000U);
    EXPECT_EQ(r.result, NX_ERROR_IO);
    EXPECT_EQ(r.completed_blocks, 0U);
}
TEST_F(GdSdio, MissingCsdWriteClassDoesNotGrantWriteAuthority) {
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    write_class = false;
    Activate();
    ASSERT_NE(nx_block_port_geometry(&port), nullptr);
    EXPECT_FALSE(nx_block_port_geometry(&port)->writable);
    const auto before = commands.size();
    EXPECT_EQ(nx_block_port_write(&port, 0U, buffer.data(), sizeof(buffer), 1U,
                                  ticks + 10000U)
                  .result,
              NX_ERROR_PERMISSION);
    EXPECT_EQ(commands.size(), before);
}
TEST_F(GdSdio, ReadyStatusDoesNotReplaceDat0ProgrammingBusyWithdrawal) {
    config.writable = true;
    port.ops = &nx_gd32_sdio_rw_ops;
    Activate();
    hold_dat0 = true;
    const auto r = nx_block_port_write(&port, 0U, buffer.data(), sizeof(buffer),
                                       1U, ticks + 10000U);
    EXPECT_EQ(r.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(r.completed_blocks, 0U);
    EXPECT_EQ(card_state, 4U);
    hold_dat0 = false;
    port_c[0x10U / 4U] |= GPIO_PIN_8;
    EXPECT_EQ(nx_block_port_sync(&port, ticks + 100000U), NX_SUCCESS);
    EXPECT_EQ(std::count(commands.begin(), commands.end(), 24U), 1);
}
