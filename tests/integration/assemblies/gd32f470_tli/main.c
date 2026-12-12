/**
 * \file            main.c
 * \brief           Two RGB565 frames on Liangshan FPC2 and the C7380512 panel
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#define WIDTH       800U
#define HEIGHT      480U
#define FRAME_BYTES (WIDTH * HEIGHT * 2U)

/* Static descriptors survive failed withdrawal, even after main returns. */
static nx_display_request_t frames[2];
static nx_memory_window_lease_t loan;

static bool visible(const nx_display_port_t* display, unsigned frame) {
    nx_time_us_t end;
    if (nx_deadline_finite_after(nx_time_now_us(), 150000U, &end) != NX_SUCCESS)
        return false;
    for (unsigned i = 0;
         i < 2000000U && !nx_deadline_expired(end, nx_time_now_us()); ++i) {
        nx_result_t r = nx_display_port_service(display);
        nx_display_snapshot_t snapshot;
        if ((r != NX_SUCCESS && r != NX_ERROR_BUSY) ||
            nx_display_port_snapshot(display, 0, &snapshot) != NX_SUCCESS ||
            snapshot.quarantined)
            return false;
        if (frame == 2U) {
            if (nx_request_state(&frames[1].base) == NX_REQUEST_SETTLED &&
                !snapshot.visible && !snapshot.pending)
                return true;
        } else if (snapshot.visible && !snapshot.pending &&
                   (frame == 0U ||
                    nx_request_state(&frames[0].base) == NX_REQUEST_SETTLED))
            return true;
    }
    return false;
}
static bool result(unsigned n, nx_result_t expected) {
    nx_result_t value;
    size_t bytes;
    return nx_request_result(&frames[n].base, &value, &bytes) == NX_SUCCESS &&
           value == expected && bytes == 0U;
}
static bool exercise(const nx_display_port_t* display,
                     const nx_memory_window_port_t* ram) {
    nx_display_constraints_t limits;
    if (nx_display_port_query(display, 0, &limits) != NX_SUCCESS ||
        limits.width != WIDTH || limits.height != HEIGHT ||
        nx_memory_window_port_acquire(ram, &loan) != NX_SUCCESS)
        return false;
    bool prepared = loan.bytes >= 2U * FRAME_BYTES;
    for (unsigned i = 0; i < 2U && prepared; ++i) {
        uintptr_t address = loan.address + i * FRAME_BYTES;
        volatile uint16_t* pixels = (volatile uint16_t*)address;
        for (size_t y = 0; y < HEIGHT; ++y)
            for (size_t x = 0; x < WIDTH; ++x)
                pixels[y * WIDTH + x] =
                    (((x >> 5U) ^ (y >> 5U) ^ i) & 1U) ? 0xf800U : 0x07e0U;
        nx_display_operation_t op = {.frame = {.data = (const uint8_t*)address,
                                               .row_bytes = WIDTH * 2U,
                                               .stride = WIDTH * 2U,
                                               .rows = HEIGHT,
                                               .span_bytes = FRAME_BYTES},
                                     .format = NX_IMAGE_RGB565,
                                     .layer = 0};
        nx_request_initialize(&frames[i].base);
        prepared = nx_display_prepare(&frames[i], &op, NX_DEADLINE_NEVER) ==
                   NX_SUCCESS;
    }
    bool exclusive = prepared && nx_display_port_submit(display, &frames[0]) ==
                                     NX_ERROR_BUSY;
    if (nx_memory_window_port_release(ram, &loan, loan.epoch) != NX_SUCCESS ||
        !exclusive)
        return false;
    for (unsigned i = 0; i < 2U; ++i) {
        if (nx_display_port_submit(display, &frames[i]) != NX_SUCCESS ||
            nx_memory_window_port_acquire(ram, &loan) != NX_ERROR_BUSY ||
            !visible(display, i))
            return false;
    }
    if (!result(0, NX_SUCCESS) ||
        nx_display_port_cancel(display, &frames[1]) != NX_SUCCESS ||
        !visible(display, 2) || !result(1, NX_ERROR_CANCELLED))
        return false;
    return nx_memory_window_port_acquire(ram, &loan) == NX_SUCCESS &&
           nx_memory_window_port_release(ram, &loan, loan.epoch) == NX_SUCCESS;
}
int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_display_port_t* display =
        nx_factory_display_ref(NX_DISPLAY_REF_PANEL);
    const nx_memory_window_port_t* ram =
        nx_factory_memory_window_ref(NX_MEMORY_WINDOW_REF_RAM);
    const nx_external_bus_port_t* bus =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_MEMORY);
    const nx_gpio_port_t* backlight =
        nx_factory_gpio_ref(NX_GPIO_REF_BACKLIGHT);
    const nx_gpio_signal_t* light =
        nx_factory_gpio_signal_ref(NX_GPIO_REF_BACKLIGHT);
    uint32_t state;
    bool ok = nx_gpio_port_read(backlight, &state) == NX_SUCCESS &&
              nx_gpio_signal_write(light, true) == NX_SUCCESS &&
              nx_external_bus_port_state(bus) == NX_EXTERNAL_BUS_PREPARED &&
              exercise(display, ram);
    if (nx_gpio_signal_write(light, false) != NX_SUCCESS)
        ok = false;
    nx_result_t stopped = NX_ERROR_BUSY;
    for (unsigned i = 0; i < 200000U && stopped == NX_ERROR_BUSY; ++i)
        stopped = nx_display_port_stop(display);
    if (stopped != NX_SUCCESS)
        return 3;
    return nx_platform_stop() == NX_SUCCESS && ok ? 0 : 2;
}
