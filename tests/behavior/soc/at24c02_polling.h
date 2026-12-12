/**
 * \file            at24c02_polling.h
 * \brief           Shared EEPROM write-cycle contract on a live polling face
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_AT24C02_POLLING_H
#define NEXUS_TEST_AT24C02_POLLING_H

#include "nexus/components/at24c02.h"
#include "nexus/core/time.h"
#include <gtest/gtest.h>

static const nx_clock_t eeprom_clock{[](void*) { return nx_time_now_us(); },
                                     nullptr};

/** \brief Each register model NACKs only the first ready probe at 0x50. */
static void expect_at24c02_write_cycle(const nx_i2c_endpoint_t* endpoint) {
    nx_at24c02_t device{};
    ASSERT_EQ(NX_SUCCESS, nx_at24c02_init(&device, endpoint, eeprom_clock, 3U));
    const uint8_t value = 0x57U;
    nx_at24c02_progress_t progress{};
    EXPECT_EQ(NX_SUCCESS,
              nx_at24c02_write(&device, 4U, &value, 1U, 500U, &progress));
    EXPECT_EQ(1U, progress.confirmed_bytes);
    EXPECT_FALSE(progress.uncertain);
    EXPECT_EQ(NX_SUCCESS, nx_at24c02_sync(&device, 600U));
    EXPECT_EQ(NX_SUCCESS, nx_at24c02_stop(&device));
}

/** \brief A failed write needs an independently recovered bus and an ACK.
 * Neither recovery step may turn the original progress into confirmation. */
template <typename StopFault>
static void expect_at24c02_write_recovery(const nx_i2c_endpoint_t* endpoint,
                                          const nx_i2c_port_t* bus,
                                          StopFault& injected_stop_error) {
    nx_at24c02_t device{};
    ASSERT_EQ(NX_SUCCESS, nx_at24c02_init(&device, endpoint, eeprom_clock, 3U));
    const uint8_t value = 0x57U;
    nx_at24c02_progress_t progress{};
    EXPECT_EQ(NX_ERROR_IO,
              nx_at24c02_write(&device, 4U, &value, 1U, 500U, &progress));
    EXPECT_EQ(NX_ERROR_BUSY, nx_at24c02_stop(&device));
    EXPECT_EQ(NX_ERROR_STATE, nx_at24c02_sync(&device, 2500U));
    injected_stop_error = {};
    ASSERT_EQ(NX_SUCCESS, nx_i2c_port_recover(bus));
    EXPECT_EQ(NX_ERROR_BUSY, nx_at24c02_stop(&device));
    EXPECT_EQ(NX_SUCCESS, nx_at24c02_sync(&device, 3000U));
    EXPECT_EQ(0U, progress.confirmed_bytes);
    EXPECT_TRUE(progress.uncertain);
    EXPECT_EQ(NX_SUCCESS, nx_at24c02_stop(&device));
}
#endif
