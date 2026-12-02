/**
 * \file            main.c
 * \brief           Read panel identity, draw a 2x2 RGB565 rectangle and stop
 * display/bus \author          Nexus Team \version         1.0.0 \date
 * 2026-12-02 \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/components/ili9341.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
static nx_ili9341_t panel;
static nx_ili9341_config_t config;
static nx_time_us_t now(void* context) {
    (void)context;
    return nx_time_now_us();
}
int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_external_bus_port_t* bank =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_DISPLAY_BUS);
    if (nx_external_bus_port_state(bank) != NX_EXTERNAL_BUS_PREPARED)
        return 2;
    config = (nx_ili9341_config_t){
        nx_factory_parallel16_ref(NX_PARALLEL16_REF_PANEL), {now, NULL}, 0};
    nx_time_us_t end;
    if (nx_deadline_finite_after(nx_time_now_us(), 800000, &end) !=
            NX_SUCCESS ||
        nx_ili9341_initialize(&panel, &config, end) != NX_SUCCESS)
        return 3;
    nx_result_t r = NX_ERROR_BUSY;
    for (unsigned i = 0; i < 2000000U && r == NX_ERROR_BUSY; ++i)
        r = nx_ili9341_service(&panel);
    if (r != NX_SUCCESS)
        return 4;
    static const uint16_t pixels[] = {0xf800, 0x07e0, 0x001f, 0xffff};
    size_t written = 0;
    r = nx_ili9341_write(&panel, 1, 2, 2, 2, pixels, 4, &written, end);
    if (nx_deadline_finite_after(nx_time_now_us(), 10000, &end) != NX_SUCCESS ||
        nx_ili9341_stop(&panel, end) != NX_SUCCESS)
        return 5;
    if (nx_external_bus_port_stop(bank) != NX_SUCCESS ||
        nx_platform_stop() != NX_SUCCESS)
        return 6;
    return r == NX_SUCCESS && written == 4 ? 0 : 7;
}
