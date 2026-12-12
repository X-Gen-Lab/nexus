/**
 * \file            reset_test.cpp
 * \brief           Capture all seven independent reset flags at actual startup
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f4xx_rcu.h"
#include "nexus/io/watchdog.h"
extern const uint32_t __gVectors[] = {0U};
}
#include <gtest/gtest.h>
#include <sys/mman.h>

TEST(Gd32BootReset, PreservesStickyFlagsAndClockControlsUntilExplicitClear) {
    void* clocks =
        mmap(reinterpret_cast<void*>(RCU_BASE & ~UINT32_C(4095)), 4096U,
             PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    ASSERT_NE(clocks, MAP_FAILED);
    void* core =
        mmap(reinterpret_cast<void*>(SCS_BASE), 4096U, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    ASSERT_NE(core, MAP_FAILED);
    const struct {
        uint32_t flag;
        uint32_t cause;
    } cases[] = {{0U, 0U},
                 {RCU_RSTSCK_PORRSTF, NX_RESET_POWER_ON},
                 {RCU_RSTSCK_EPRSTF, NX_RESET_PIN},
                 {RCU_RSTSCK_SWRSTF, NX_RESET_SOFTWARE},
                 {RCU_RSTSCK_FWDGTRSTF, NX_RESET_IWDG},
                 {RCU_RSTSCK_WWDGTRSTF, NX_RESET_WWDG},
                 {RCU_RSTSCK_LPRSTF, NX_RESET_LOW_POWER},
                 {RCU_RSTSCK_BORRSTF, NX_RESET_BROWNOUT},
                 {RCU_RSTSCK_FWDGTRSTF | RCU_RSTSCK_BORRSTF | RCU_RSTSCK_EPRSTF,
                  NX_RESET_IWDG | NX_RESET_BROWNOUT | NX_RESET_PIN}};
    for (const auto& item : cases) {
        const uint32_t initial =
            item.flag | RCU_RSTSCK_IRC32KSTB | RCU_RSTSCK_IRC32KEN;
        RCU_RSTSCK = initial;
        SystemInit();
        EXPECT_EQ(RCU_RSTSCK, initial);
        EXPECT_EQ(nx_reset_cause(), item.cause);
        RCU_RSTSCK = 0U;
        EXPECT_EQ(nx_reset_cause(), item.cause);
        EXPECT_EQ(RCU_RSTSCK, 0U);
    }
    EXPECT_EQ(munmap(core, 4096U), 0);
    EXPECT_EQ(munmap(clocks, 4096U), 0);
}
