/**
 * \file            entropy_test.cpp
 * \brief           GD32F470 entropy clock and error handling tests
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f4xx_entropy.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_trng.h"
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32_trng_recovery.h"
uint32_t __real_trng_get_true_random_data(void);
uint32_t __wrap_trng_get_true_random_data(void);
}
#include <gtest/gtest.h>
#include <sys/mman.h>
namespace {
bool auto_stable;
bool source_live;
bool after_data_error;
bool keep_oscillator;
bool keep_seed_error;
unsigned barriers;
unsigned read_count;
nx_time_us_t ticks;
nx_time_us_t stable_at;
nx_time_us_t read_clock(void*) {
    return ticks++;
}
bool last_enable, inject_seed_on_ack;
unsigned disable_edges, enable_edges;
uint32_t flags_at_disable;
class Gd32Entropy : public testing::Test {
  protected:
    nx_gd32_entropy_state_t state{};
    nx_entropy_port_t port{&nx_gd32_entropy_ops, &state};
    void* rcu{MAP_FAILED};
    void* registers{MAP_FAILED};
    void* cortex{MAP_FAILED};
    void SetUp() override {
        const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
        rcu = mmap(reinterpret_cast<void*>(RCU_BASE & ~0xfffU), 4096U,
                   PROT_READ | PROT_WRITE, flags, -1, 0);
        registers = mmap(reinterpret_cast<void*>(TRNG_BASE & ~0xfffU), 4096U,
                         PROT_READ | PROT_WRITE, flags, -1, 0);
        cortex = mmap(reinterpret_cast<void*>(SCS_BASE), 4096U,
                      PROT_READ | PROT_WRITE, flags, -1, 0);
        ASSERT_NE(rcu, MAP_FAILED);
        ASSERT_NE(registers, MAP_FAILED);
        ASSERT_NE(cortex, MAP_FAILED);
        auto_stable = source_live = true;
        after_data_error = keep_oscillator = keep_seed_error = false;
        read_count = barriers = 0U;
        last_enable = inject_seed_on_ack = false;
        disable_edges = enable_edges = 0U;
        flags_at_disable = 0U;
        ticks = 10U;
        stable_at = 0U;
    }
    void TearDown() override {
        for (void* p : {rcu, registers, cortex}) {
            if (p != MAP_FAILED) {
                EXPECT_EQ(munmap(p, 4096U), 0);
            }
        }
    }
    void open() {
        ASSERT_EQ(nx_gd32_entropy_prepare(&state), NX_SUCCESS);
    }
    void expect_late_ready(nx_time_us_t at) {
        auto_stable = false;
        stable_at = at;
        EXPECT_EQ(nx_gd32_entropy_prepare(&state), NX_ERROR_TIMEOUT);
        EXPECT_EQ(ticks, at);
        EXPECT_FALSE(state.mux);
        EXPECT_EQ(enable_edges, 0U);
        EXPECT_TRUE(state.oscillator);
        EXPECT_TRUE(state.gate);
        EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
        EXPECT_EQ(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN, 0U);
        EXPECT_EQ(RCU_AHB2EN & RCU_AHB2EN_TRNGEN, 0U);
    }
    void put(uint32_t value) {
        TRNG_DATA = value;
        TRNG_STAT = TRNG_STAT_DRDY;
    }
};
} /* namespace */
TEST_F(Gd32Entropy, FirstSampleIsWithheldAndDistinctSamplesArePublished) {
    open();
    uint32_t out = 0xa5U;
    put(0x123U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_BUSY);
    EXPECT_EQ(out, 0xa5U);
    put(0x456U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_SUCCESS);
    EXPECT_EQ(out, 0x456U);
    EXPECT_EQ(read_count, 2U);
    ASSERT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    EXPECT_EQ(RCU_ADDCTL & (RCU_ADDCTL_CK48MSEL | RCU_ADDCTL_IRC48MEN), 0U);
    EXPECT_EQ(RCU_AHB2EN & RCU_AHB2EN_TRNGEN, 0U);
}
TEST_F(Gd32Entropy, EqualWordLatchesErrorAndRestartPrimesAgain) {
    open();
    uint32_t out = 11U;
    put(0U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_BUSY);
    put(0U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_IO);
    put(1U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_IO);
    EXPECT_EQ(out, 11U);
    ASSERT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    TRNG_STAT = 0U;
    open();
    put(0x22U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_BUSY);
}
TEST_F(Gd32Entropy,
       RejectsEveryCurrentOrLatchedClockAndSeedErrorBeforeDataRead) {
    for (uint32_t flag : {static_cast<uint32_t>(TRNG_STAT_CECS),
                          static_cast<uint32_t>(TRNG_STAT_CEIF),
                          static_cast<uint32_t>(TRNG_STAT_SECS),
                          static_cast<uint32_t>(TRNG_STAT_SEIF)}) {
        TRNG_STAT = 0U;
        open();
        put(3U);
        TRNG_STAT |= flag;
        uint32_t out = 99U;
        EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_IO);
        EXPECT_EQ(out, 99U);
        EXPECT_EQ(read_count, 0U);
        EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    }
}
TEST_F(Gd32Entropy, ErrorDuringDataReadSuppressesPublication) {
    open();
    uint32_t out = 13U;
    put(1U);
    ASSERT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_BUSY);
    after_data_error = true;
    put(2U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_IO);
    EXPECT_EQ(out, 13U);
}
TEST_F(Gd32Entropy, DeadlineErasesEntireOutputWhenDataNeverBecomesReady) {
    open();
    const nx_clock_t clock{read_clock, nullptr};
    uint8_t out[4] = {1U, 2U, 3U, 4U};
    EXPECT_EQ(nx_entropy_fill(&port, out, sizeof(out), &clock, ticks + 6U),
              NX_ERROR_TIMEOUT);
    for (uint8_t v : out)
        EXPECT_EQ(v, 0U);
    EXPECT_EQ(read_count, 0U);
}
TEST_F(Gd32Entropy, NoOscillatorStabilityIsBoundedAndCloseRestoresTheGate) {
    auto_stable = false;
    const auto result = nx_gd32_entropy_prepare(&state);
    EXPECT_EQ(result, NX_ERROR_TIMEOUT);
    EXPECT_LT(barriers, 70000U);
    EXPECT_EQ(TRNG_CTL, 0U);
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB2EN & RCU_AHB2EN_TRNGEN, 0U);
    EXPECT_EQ(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN, 0U);
}
TEST_F(Gd32Entropy, OscillatorNeedsAFiniteBudgetBeforeTakingTheGates) {
    ticks = NX_DEADLINE_NEVER - 2000U;
    EXPECT_EQ(nx_gd32_entropy_prepare(&state), NX_ERROR_EXHAUSTED);
    EXPECT_EQ(RCU_AHB2EN & RCU_AHB2EN_TRNGEN, 0U);
    EXPECT_EQ(RCU_ADDCTL, 0U);
    EXPECT_EQ(enable_edges, 0U);
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);

    ticks = NX_DEADLINE_NEVER;
    EXPECT_EQ(nx_gd32_entropy_prepare(&state), NX_ERROR_INVALID);
    ticks = NX_DEADLINE_NEVER - 2001U;
    ASSERT_EQ(nx_gd32_entropy_prepare(&state), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
}
TEST_F(Gd32Entropy, OscillatorReadyAtExpiryCannotSwitchTheMux) {
    expect_late_ready(ticks + 2000U);
}
TEST_F(Gd32Entropy, LostTimebaseAtOscillatorReadyCannotSwitchTheMux) {
    expect_late_ready(NX_DEADLINE_NEVER);
}
TEST_F(Gd32Entropy, OscillatorReadyJustBeforeExpiryCanStartTheGenerator) {
    auto_stable = false;
    stable_at = ticks + 1999U;
    open();
    EXPECT_EQ(ticks, stable_at);
    EXPECT_EQ(enable_edges, 1U);
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
}
TEST_F(Gd32Entropy, OtherClockConsumersPreventMuxTakeoverAndStopCanBeRetried) {
    RCU_APB2EN = RCU_APB2EN_SDIOEN;
    EXPECT_EQ(nx_gd32_entropy_admit(&state), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_ADDCTL, 0U);
    RCU_APB2EN = 0U;
    open();
    RCU_AHB2EN |= RCU_AHB2EN_USBFSEN;
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_ERROR_BUSY);
    EXPECT_NE(RCU_ADDCTL & RCU_ADDCTL_CK48MSEL, 0U);
    EXPECT_NE(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN, 0U);
    RCU_AHB2EN &= ~static_cast<uint32_t>(RCU_AHB2EN_USBFSEN);
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    EXPECT_EQ(RCU_ADDCTL & RCU_ADDCTL_CK48MSEL, 0U);
}
TEST_F(Gd32Entropy, SharedStableClockIsPreservedAndForeignGeneratorIsRejected) {
    RCU_ADDCTL =
        RCU_ADDCTL_CK48MSEL | RCU_ADDCTL_IRC48MEN | RCU_ADDCTL_IRC48MSTB;
    RCU_AHB2EN = RCU_AHB2EN_TRNGEN | RCU_AHB2EN_USBFSEN;
    trng_enable();
    EXPECT_EQ(nx_gd32_entropy_admit(&state), NX_ERROR_BUSY);
    trng_disable();
    open();
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    EXPECT_NE(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN, 0U);
    EXPECT_NE(RCU_ADDCTL & RCU_ADDCTL_CK48MSEL, 0U);
    EXPECT_NE(RCU_AHB2EN & RCU_AHB2EN_TRNGEN, 0U);
}
TEST_F(Gd32Entropy, LostClockOrResetCannotProduceAWordOrDiscardALease) {
    open();
    uint32_t out = 111U;
    RCU_AHB2EN &= ~static_cast<uint32_t>(RCU_AHB2EN_TRNGEN);
    put(7U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_STATE);
    EXPECT_EQ(out, 111U);
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_ERROR_IO);
    RCU_AHB2EN |= RCU_AHB2EN_TRNGEN;
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
}
TEST_F(Gd32Entropy,
       FailedOscillatorReleaseKeepsReceiptAndPreservesAnOlderReadyEvent) {
    RCU_ADDINT = RCU_ADDINT_IRC48MSTBIF;
    open();
    keep_oscillator = true;
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_ERROR_IO);
    EXPECT_TRUE(state.oscillator);
    keep_oscillator = false;
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    EXPECT_FALSE(state.oscillator);
    EXPECT_NE(RCU_ADDINT & RCU_ADDINT_IRC48MSTBIF, 0U);
}
TEST_F(Gd32Entropy,
       FreshOscillatorReadyEventIsReleasedAndOutputCannotAliasState) {
    open();
    EXPECT_NE(RCU_ADDINT & RCU_ADDINT_IRC48MSTBIF, 0U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &state.previous),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    EXPECT_EQ(RCU_ADDINT & RCU_ADDINT_IRC48MSTBIF, 0U);
}
TEST_F(Gd32Entropy,
       StaleReadyWordFromAnEarlierSessionCannotPrimeTheNewSequence) {
    put(7U);
    open();
    uint32_t output = 0x99U;
    EXPECT_EQ(nx_entropy_port_try_read(&port, &output), NX_ERROR_BUSY);
    put(8U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &output), NX_ERROR_BUSY);
    EXPECT_EQ(output, 0x99U);
    put(9U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &output), NX_SUCCESS);
    EXPECT_EQ(output, 9U);
}
TEST_F(Gd32Entropy, StuckSeedStatusRetainsTheGeneratorUntilVerifiedRecovery) {
    open();
    put(7U);
    TRNG_STAT |= TRNG_STAT_SEIF;
    uint32_t output = 2U;
    EXPECT_EQ(nx_entropy_port_try_read(&port, &output), NX_ERROR_IO);
    keep_seed_error = true;
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_ERROR_IO);
    EXPECT_TRUE(state.generator);
    keep_seed_error = false;
    EXPECT_EQ(nx_gd32_entropy_close(&state), NX_SUCCESS);
    EXPECT_FALSE(state.generator);
}
extern "C" bool nx_gd32_system_ready(void) {
    return source_live;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return ticks;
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
    return nx_arch_irq_state_t{0U};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t) {
}
extern "C" void nx_arch_dsb(void) {
    ++barriers;
    const bool enabled = (TRNG_CTL & TRNG_CTL_TRNGEN) != 0U;
    if (enabled && !last_enable)
        ++enable_edges;
    if (!enabled && last_enable) {
        ++disable_edges;
        flags_at_disable = TRNG_STAT & (TRNG_STAT_SEIF | TRNG_STAT_CEIF);
    }
    last_enable = enabled;
    if (!(TRNG_CTL & TRNG_CTL_TRNGEN))
        TRNG_STAT &= ~static_cast<uint32_t>(TRNG_STAT_SECS);
    if (keep_seed_error)
        TRNG_STAT |= TRNG_STAT_SEIF;
    if (keep_oscillator)
        RCU_ADDCTL |= RCU_ADDCTL_IRC48MEN;
    if (auto_stable && (RCU_ADDCTL & RCU_ADDCTL_IRC48MEN) != 0U &&
        !(RCU_ADDCTL & RCU_ADDCTL_IRC48MSTB)) {
        if (stable_at != 0U)
            ticks = stable_at;
        RCU_ADDCTL |= RCU_ADDCTL_IRC48MSTB;
        RCU_ADDINT |= RCU_ADDINT_IRC48MSTBIF;
    } else if (stable_at != 0U && (RCU_ADDCTL & RCU_ADDCTL_IRC48MEN)) {
        auto_stable = true;
    }
    if (RCU_ADDINT & RCU_ADDINT_IRC48MSTBIC)
        RCU_ADDINT &= ~static_cast<uint32_t>(RCU_ADDINT_IRC48MSTBIC |
                                             RCU_ADDINT_IRC48MSTBIF);
    if ((RCU_ADDCTL & RCU_ADDCTL_IRC48MEN) == 0U)
        RCU_ADDCTL &= ~static_cast<uint32_t>(RCU_ADDCTL_IRC48MSTB);
}
extern "C" uint32_t __wrap_trng_get_true_random_data(void) {
    ++read_count;
    uint32_t value = __real_trng_get_true_random_data();
    TRNG_STAT &= ~static_cast<uint32_t>(TRNG_STAT_DRDY);
    if (after_data_error)
        TRNG_STAT |= TRNG_STAT_SEIF;
    return value;
}

extern "C" void __real_nx_gd32_trng_ack(uint32_t flags);
extern "C" void __wrap_nx_gd32_trng_ack(uint32_t flags) {
    if (inject_seed_on_ack) {
        TRNG_STAT |= TRNG_STAT_SEIF;
        inject_seed_on_ack = false;
    }
    const uint32_t previous_status = TRNG_STAT;
    __real_nx_gd32_trng_ack(flags);
    const uint32_t bus_write = TRNG_STAT;
    EXPECT_EQ(bus_write, (TRNG_STAT_SEIF | TRNG_STAT_CEIF) & ~flags);
    TRNG_STAT =
        previous_status &
        (bus_write | ~static_cast<uint32_t>(TRNG_STAT_SEIF | TRNG_STAT_CEIF));
}
TEST_F(Gd32Entropy,
       ClockRecoveryWaitsForHealthyRatioAndPreservesLastGoodComparison) {
    open();
    uint32_t out = 37U;
    put(5U);
    ASSERT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_BUSY);
    put(6U);
    ASSERT_EQ(nx_entropy_port_try_read(&port, &out), NX_SUCCESS);
    put(99U);
    TRNG_STAT |= TRNG_STAT_CEIF | TRNG_STAT_CECS;
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_IO);
    EXPECT_EQ(nx_gd32_trng_recover(&port), NX_ERROR_BUSY);
    EXPECT_NE(TRNG_STAT & TRNG_STAT_CEIF, 0U);
    TRNG_STAT &= ~static_cast<uint32_t>(TRNG_STAT_CECS);
    EXPECT_EQ(nx_gd32_trng_recover(&port), NX_SUCCESS);
    EXPECT_EQ(out, 6U);
    EXPECT_EQ(TRNG_CTL & TRNG_CTL_TRNGEN, TRNG_CTL_TRNGEN);
    EXPECT_EQ(state.previous, 6U);
    EXPECT_EQ(disable_edges, 0U);
    put(6U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_IO);
    EXPECT_EQ(nx_gd32_trng_recover(&port), NX_ERROR_STATE);
}
TEST_F(Gd32Entropy,
       SeedRecoveryDiscardsInvalidWordTogglesEnableAndRequiresFreshPriming) {
    open();
    uint32_t out = 31U;
    put(8U);
    ASSERT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_BUSY);
    put(9U);
    TRNG_STAT |= TRNG_STAT_SEIF | TRNG_STAT_SECS;
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_IO);
    EXPECT_EQ(read_count, 1U);
    EXPECT_EQ(nx_gd32_trng_recover(&port), NX_SUCCESS);
    EXPECT_EQ(TRNG_STAT & (TRNG_STAT_DRDY | TRNG_STAT_SEIF), 0U);
    EXPECT_EQ(out, 31U);
    EXPECT_EQ(disable_edges, 1U);
    EXPECT_EQ(enable_edges, 2U);
    EXPECT_EQ(flags_at_disable, 0U);
    put(21U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_BUSY);
    put(22U);
    EXPECT_EQ(nx_entropy_port_try_read(&port, &out), NX_SUCCESS);
    EXPECT_EQ(out, 22U);
}
TEST_F(Gd32Entropy,
       ASeedLatchArrivingDuringClockAcknowledgeSurvivesForRestart) {
    open();
    uint32_t out = 123U;
    put(10U);
    TRNG_STAT |= TRNG_STAT_CEIF;
    ASSERT_EQ(nx_entropy_port_try_read(&port, &out), NX_ERROR_IO);
    inject_seed_on_ack = true;
    EXPECT_EQ(nx_gd32_trng_recover(&port), NX_ERROR_IO);
    EXPECT_NE(TRNG_STAT & TRNG_STAT_SEIF, 0U);
    EXPECT_EQ(disable_edges, 0U);
    EXPECT_EQ(nx_gd32_trng_recover(&port), NX_SUCCESS);
    EXPECT_EQ(disable_edges, 1U);
    EXPECT_EQ(flags_at_disable, 0U);
    EXPECT_EQ(out, 123U);
}
