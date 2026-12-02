/**
 * \file            main.c
 * \brief           Explicit non-destructive SDHC activation/read/shutdown
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/block.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
static _Alignas(uint32_t) uint8_t sector[512];
int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_block_port_t* media = nx_factory_block_ref(NX_BLOCK_REF_MEDIA);
    nx_time_us_t end;
    bool companions_ready = true;
#ifdef NX_ADC_REF_SENSOR
    nx_adc_info_t adc;
    companions_ready = nx_adc_port_info(nx_factory_adc_ref(NX_ADC_REF_SENSOR),
                                        &adc) == NX_SUCCESS;
#endif
#ifdef NX_EXTERNAL_BUS_REF_BANKED
    const nx_external_bus_port_t* bus =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_BANKED);
    companions_ready = companions_ready && nx_external_bus_port_state(bus) ==
                                               NX_EXTERNAL_BUS_PREPARED;
#endif
#ifdef NX_MEMORY_WINDOW_REF_WORK_SRAM
    nx_memory_window_geometry_t sram;
    const nx_memory_window_port_t* window =
        nx_factory_memory_window_ref(NX_MEMORY_WINDOW_REF_WORK_SRAM);
    companions_ready =
        companions_ready &&
        nx_memory_window_port_geometry(window, &sram) == NX_SUCCESS &&
        sram.address == UINT32_C(0x68000000) &&
        sram.bytes == UINT32_C(0x100000);
#endif
    bool read = false;
    if (companions_ready &&
        nx_deadline_finite_after(nx_time_now_us(), 1500000U, &end) ==
            NX_SUCCESS &&
        nx_block_port_activate(media, end) == NX_SUCCESS) {
        const nx_block_geometry_t* g = nx_block_port_geometry(media);
        if (g != NULL && !g->writable && g->block_bytes == 512U &&
            nx_deadline_finite_after(nx_time_now_us(), 250000U, &end) ==
                NX_SUCCESS) {
            nx_block_io_result_t result =
                nx_block_port_read(media, 0U, sector, sizeof(sector), 1U, end);
            read = result.result == NX_SUCCESS && result.completed_blocks == 1U;
        }
    }
    if (nx_deadline_finite_after(nx_time_now_us(), 1000000U, &end) !=
            NX_SUCCESS ||
        nx_block_port_stop(media, end) != NX_SUCCESS)
        return 2;
    return nx_platform_stop() == NX_SUCCESS && read ? 0 : 3;
}
